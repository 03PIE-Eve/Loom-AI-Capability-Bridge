/** @file tools.cpp
 * @brief 能力白名单、字段投影、原始 JSON 参数和有类型回执摘要。
 */
#include "tools.hpp"
#include <json.hpp>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <limits>
#include <utility>

namespace loom_ai::bridge {
namespace {
using Json = nlohmann::json;

/** @brief 按平台的扁平标量协议读取，遇到重复键和超出 int64 范围的整数字面量立即失败。 */
class Arguments final : public nlohmann::json_sax<Json> {
public:
    p::Fields values;
    bool start_object(std::size_t) override { return !std::exchange(started_, true); }
    bool end_object() override { return started_ && key_.empty(); }
    bool key(string_t& name) override
    {
        if (name.empty() || values.count(name) || values.size() >= 32) return false;
        key_ = name;
        return true;
    }
    bool number_integer(number_integer_t n) override { return add(n); }
    bool number_unsigned(number_unsigned_t n) override
    {
        return n <= std::uint64_t((std::numeric_limits<std::int64_t>::max)()) && add(std::int64_t(n));
    }
    bool number_float(number_float_t value, const string_t& literal) override
    {
        return std::isfinite(value) && literal.find_first_of(".eE") != string_t::npos && add(value);
    }
    bool boolean(bool b) override { return add(b); }
    bool string(string_t& s) override { return add(s); }
    bool null() override { return false; }
    bool binary(binary_t&) override { return false; }
    bool start_array(std::size_t) override { return false; }
    bool end_array() override { return false; }
    bool parse_error(std::size_t, const std::string&, const nlohmann::detail::exception&) override { return false; }

private:
    /** @brief 只接受对象中已有键的值，根标量不能充当空参数对象。 */
    bool add(p::Scalar value)
    {
        return started_ && !key_.empty() && values.emplace(std::exchange(key_, {}), std::move(value)).second;
    }

    bool started_ = false;
    std::string key_;
};

/** @brief 配置数组不允许空字符串或重复项，不改变业务声明的顺序。 */
bool strings(const QJsonValue& value, QStringList& entries)
{
    if (!value.isArray()) return false;
    for (const auto& item : value.toArray()) {
        const auto name = item.toString();
        if (name.isEmpty() || entries.contains(name)) return false;
        entries.append(name);
    }
    return true;
}

/** @brief 平台校验过的字段映射为模型协议，保留可选字段。 */
QJsonObject schema(const p::Schema& fields)
{
    constexpr std::array types{"string", "integer", "number", "boolean"};
    QJsonObject properties;
    QJsonArray required;
    for (const auto& field : fields) {
        const auto key = QString::fromStdString(field.name);
        properties.insert(key, QJsonObject{{"type", types.at(static_cast<size_t>(field.type))}});
        if (field.required) required.append(key);
    }
    return {{"type", "object"}, {"properties", properties}, {"required", required}, {"additionalProperties", false}};
}

/** @brief 只允许新建工作区批准目录下的单个普通文件，模型不得构造绝对路径或设备名。 */
bool localPath(const Rule& rule, p::Fields& fields)
{
    if (rule.pathField.isEmpty()) return true;
    auto found = fields.find(rule.pathField.toStdString());
    if (found == fields.end() || !std::holds_alternative<std::string>(found->second)) return false;
    const auto name = QString::fromStdString(std::get<std::string>(found->second));
    static const QRegularExpression leaf(R"(\A[A-Za-z0-9_-]{1,64}\.[A-Za-z0-9]{1,12}\z)");
    static const QRegularExpression device(R"(\A(CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])\.)",
                                            QRegularExpression::CaseInsensitiveOption);
    if (!leaf.match(name).hasMatch() || device.match(name).hasMatch()) return false;
    QDir dir(rule.directory);
    if (!dir.exists() || dir.canonicalPath() != rule.directory) return false;
    const QFileInfo target(dir, name);
    if (target.exists() || target.isSymLink()) return false;
    found->second = target.absoluteFilePath().toStdString();
    return true;
}

/** @brief 不通过 QJsonValue 的 double 表示中转整型字段。 */
Json scalar(const p::Scalar& value)
{
    return std::visit([](const auto& item) { return Json(item); }, value);
}
} // namespace

std::optional<Policy> policy(const std::string& config)
{
    const auto raw = QByteArray::fromStdString(config).trimmed();
    if (raw.isEmpty()) return Policy{};
    const auto doc = QJsonDocument::fromJson(raw);
    if (!doc.isObject()) return {};
    const auto root = doc.object();
    Policy rules;
    if (root.isEmpty()) return rules;
    if (root.size() != 1 || !root["capabilities"].isArray()) return {};
    for (const auto& entry : root["capabilities"].toArray()) {
        if (rules.size() >= 32) return {};
        const auto object = entry.toObject();
        const auto id = object["id"].toString();
        Rule rule{};
        rule.version = object["version"].toString();
        if (rules.contains(id) || id.isEmpty() || rule.version.isEmpty() ||
            !strings(object["permissions"], rule.permissions) || rule.permissions.isEmpty() ||
            !strings(object["outputs"], rule.outputs)) return {};
        if (object["effect"] == "read") rule.effect = p::EffectKind::Read;
        else if (object["effect"] == "write") rule.effect = p::EffectKind::Write;
        else if (object["effect"] == "external") rule.effect = p::EffectKind::External;
        else return {};
        if (object["execution"] == "direct") rule.execution = p::Execution::Direct;
        else if (object["execution"] == "tracked") rule.execution = p::Execution::Tracked;
        else return {};
        if (object.contains("pathField")) {
            rule.pathField = object["pathField"].toString();
            QFileInfo dir(object["directory"].toString());
            if (object.size() != 8 || rule.pathField.isEmpty() || rule.outputs.contains(rule.pathField) ||
                !dir.isAbsolute() || !dir.isDir() || dir.isSymLink() || dir.canonicalFilePath().isEmpty()) return {};
            rule.directory = dir.canonicalFilePath();
        } else if (object.size() != 6) return {};
        if (id == "document.export" && (rule.pathField != "path" || !rule.outputs.isEmpty())) return {};
        rules.insert(id, rule);
    }
    return rules;
}

std::optional<Selection> select(const Policy& rules, const p::Registration& registration,
                                const QString& generation, bool tasks)
{
    const auto& d = registration.descriptor;
    const auto id = QString::fromStdString(d.id);
    const auto it = rules.constFind(id);
    const auto version = QString("%1.%2.%3").arg(d.version[0]).arg(d.version[1]).arg(d.version[2]);
    const bool tracked = d.execution == p::Execution::Tracked;
    if (it == rules.cend() || !registration.revision.valid() || generation.isEmpty() || !p::valid(d) ||
        (tracked && !tasks) || d.effect != it->effect || d.execution != it->execution || it->version != version) return {};
    QStringList permissions;
    for (const auto& value : d.permissions) permissions.append(QString::fromStdString(value));
    if (permissions != it->permissions) return {};
    for (const auto& name : it->outputs)
        if (std::none_of(d.outputSchema.begin(), d.outputSchema.end(),
                         [&](const auto& field) { return field.name == name.toStdString(); })) return {};
    if (!it->pathField.isEmpty() && std::none_of(d.inputSchema.begin(), d.inputSchema.end(), [&](const auto& field) {
        return field.name == it->pathField.toStdString() && field.type == p::FieldType::String && field.required;
    })) return {};
    const auto revision = registration.revision.value();
    const auto name = QString("loom_%1").arg(revision);
    auto description = id + " " + QString::fromStdString(d.description);
    if (!it->pathField.isEmpty()) description += " Use a new filename only for " + it->pathField + ".";
    ToolDescription tool{name, generation + "/" + QString::number(revision),
        {{"name", name}, {"description", description}, {"parameters", schema(d.inputSchema)}}};
    return Selection{{tool, id, version, revision, tracked}, registration, *it};
}

std::optional<p::Fields> parameters(const Selection& selected, const QByteArray& raw)
{
    Arguments input;
    if (raw.isEmpty() || raw.size() > 64 * 1024 || raw.contains('\0') ||
        !Json::sax_parse(raw.constData(), raw.constData() + raw.size(), &input) ||
        !localPath(selected.rule, input.values) ||
        !p::matches(selected.registration.descriptor.inputSchema, input.values)) return {};
    return std::move(input.values);
}

QByteArray digest(const p::Fields& fields)
{
    Json values = Json::array();
    for (const auto& [key, value] : fields) values.push_back({key, value.index(), scalar(value)});
    return QCryptographicHash::hash(QByteArray::fromStdString(values.dump()), QCryptographicHash::Sha256).toHex();
}

QString project(const Selection& selected, const p::Fields& output)
{
    if (!p::matches(selected.registration.descriptor.outputSchema, output)) return {};
    Json result = Json::object();
    if (selected.rule.outputs.isEmpty()) result["completed"] = true;
    for (const auto& name : selected.rule.outputs) {
        const auto found = output.find(name.toStdString());
        if (found != output.end()) result[found->first] = scalar(found->second);
    }
    try {
        const auto text = result.dump();
        return text.size() <= 16384 ? QString::fromStdString(text) : QString{};
    } catch (const Json::exception&) {
        return {};
    }
}
} // namespace loom_ai::bridge

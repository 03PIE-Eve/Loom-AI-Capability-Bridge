/** @file bridge_tests.cpp
 * @brief 验证模型参数边界、使用真实上下文的异步审批及受管提交竞争。
 */
#include "fixture.hpp"
#include <QDir>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <iostream>

namespace loom_ai::bridge::test {
/** @brief 工具映射复用四类平台字段，禁止经浮点往返和多义输入。 */
void fields()
{
    const auto choice = select(*policy(config), entry(), "bridge", false).value();
    const auto tool = choice.offer.tool.function;
    const auto schema = tool["parameters"].toObject();
    const auto properties = schema["properties"].toObject();
    check(tool["name"].toString().startsWith("loom_") && !schema["additionalProperties"].toBool(true) &&
          schema["required"].toArray() == QJsonArray{"id"} && properties.size() == 4 &&
          properties["id"].toObject()["type"] == "string" && properties["page"].toObject()["type"] == "integer" &&
          properties["preview"].toObject()["type"] == "boolean" && properties["scale"].toObject()["type"] == "number",
          "schema");
    const auto exact = parameters(choice, R"({"page":9223372036854775807,"id":"x","scale":0.5,"preview":true})");
    check(exact && std::get<std::int64_t>(exact->at("page")) == INT64_MAX, "int64 changed");
    check(digest(*exact) == digest(*parameters(choice,
          R"({"id":"x","scale":0.5,"preview":true,"page":9223372036854775807})")), "key ordering");
    check(digest(*parameters(choice, R"({"id":"x","scale":1})")) !=
          digest(*parameters(choice, R"({"id":"x","scale":1.0})")), "typed digest");
    for (const auto* invalid : {"[]", "{}", "true", R"({"id":1})", R"({"id":"x","id":"x"})",
             R"({"id":"x","\u0069d":"y"})", R"({"id":"x","extra":1})", R"({"id":"x","preview":0})",
             R"({"id":"x","page":1.0})", R"({"id":"x","page":9223372036854775808})",
             R"({"id":"x","scale":1e500})", R"({"id":"x","scale":18446744073709551616})",
             R"({"id":"x","scale":null})", R"({"id":"x","scale":{"x":1}})", R"({"id":"x"}{})"})
        check(!parameters(choice, invalid), invalid);
    check(!parameters(choice, QByteArray(R"({"id":"x"})") + '\0' + "{}"), "embedded zero");
    check(project(choice, {{"words", std::int64_t(4)}, {"hidden", std::string("no")}}) ==
          R"({"words":4})", "unapproved output");
}

/** @brief 名称、权限、版本、路径和输出都受工作区限制。 */
void rules()
{
    auto rules = policy(config).value();
    auto cap = entry();
    check(!select({}, cap, "one", true) && !policy("[]") && !policy(R"({"new":true})"), "open default");
    const auto expected = select(rules, cap, "one", false).value().offer;
    check(!samePlatformOffer(expected, select(rules, cap, "two", true)->offer), "generation mismatch");
    cap.revision = pr::allocateOperationId();
    check(!samePlatformOffer(expected, select(rules, cap, "one", true)->offer), "revision mismatch");
    cap.descriptor.permissions.emplace_back("file.write");
    check(!select(rules, cap, "one", true), "permissions widened");
    cap = entry();
    ++cap.descriptor.version[2];
    check(!select(rules, cap, "one", true), "changed version");
    QTemporaryDir dir;
    check(dir.isValid(), "temporary directory");
    const auto json = QJsonObject{{"id", "document.export"}, {"version", "1.0.0"}, {"effect", "write"},
        {"execution", "tracked"}, {"permissions", QJsonArray{"file.write"}}, {"outputs", QJsonArray{}},
        {"pathField", "path"}, {"directory", dir.path()}};
    rules = *policy(QJsonDocument(QJsonObject{{"capabilities", QJsonArray{json}}}).toJson().toStdString());
    cap = {{"document.export", {1, 0, 0}, "Export", {{"path"}}, {{"path"}},
           p::EffectKind::Write, {"file.write"}, p::Execution::Tracked}, pr::allocateOperationId()};
    check(!select(rules, cap, "one", false), "no Task service");
    const auto choice = select(rules, cap, "one", true).value();
    const auto valid = parameters(choice, R"({"path":"out.txt"})");
    check(valid && project(choice, *valid) == R"({"completed":true})", "path disclosure");
    for (const auto* leaf : {"../outside.txt", "out/sub.txt", "C:other.txt", "nul.txt", "COM1.log", ".txt"})
        check(!parameters(choice, QByteArray("{\"path\":\"") + leaf + "\"}"), "invalid path");
    QFile file(dir.filePath("out.txt"));
    check(file.open(QIODevice::WriteOnly) && !parameters(choice, R"({"path":"out.txt"})"), "overwrite");
}

/** @brief 单次审批，控制停用、撤回、拒绝、披露与外部提交的先后关系。 */
void scenario(QString name)
{
    const bool tracked = name.startsWith("tracked");
    auto scheduler = std::make_shared<pr::qt::QtScheduler>();
    pr::Kernel kernel(scheduler);
    auto services = std::make_shared<Services>();
    auto policyText = QString::fromUtf8(config);
    if (tracked) {
        policyText.replace("direct", "tracked");
        services->item.descriptor.execution = p::Execution::Tracked;
    }
    auto platform = kernel.registerPlugin("test.platform", [services](pr::Context context) {
        context.provide<p::Capabilities>(p::capabilityKey, services).value();
        context.provide<p::Consent>(p::consentKey, services).value();
        return pr::completedTask();
    }, {}, {pr::ServiceOutput::of<p::Capabilities>(p::capabilityKey),
            pr::ServiceOutput::of<p::Consent>(p::consentKey)}).value();
    kernel.mount(platform).value();
    auto tasks = kernel.registerPlugin("test.tasks", [services](pr::Context context) {
        context.provide<p::Tasks>(p::taskKey, services).value();
        return pr::completedTask();
    }, {}, {pr::ServiceOutput::of<p::Tasks>(p::taskKey)}).value();
    int shares = 0;
    auto bridge = kernel.registerPlugin("test.bridge", [&](pr::Context context) {
        return activate(context, [&](const QString& capability, const QString& text, Cancelled stop, Decision reply) {
            ++shares;
            check(!stop() && capability == "document.stats" && text == R"({"words":17})", "share payload");
            reply(name != "withhold");
        });
    }, requirements(), outputs()).value();
    auto owner = kernel.mount(bridge, policyText.toStdString()).value();
    auto lookup = [&] { return kernel.services().find<PlatformToolsPort>({platformToolsKey}); };
    waitFor([&] { return lookup().hasValue(); });
    auto port = lookup().value();
    QVector<PlatformOffer> candidates;
    const auto visible = [&] {
        port.withService([&](PlatformToolsPort& source) { candidates = source.offers(); }).value();
        return !candidates.isEmpty();
    };
    // 目录和桥都在线，只有受管能力须等待 Task。重挂后仍通过原桥引用审批并验证取消。
    if (tracked) {
        check(!visible(), "tracked offer without tasks");
        auto first = kernel.mount(tasks).value();
        waitFor(visible);
        auto stop = first.stop();
        waitFor([&] { return stop.isReady(); });
        check(stop.tryResult()->value().quiescent && !visible(), "retired tasks still visible");
        kernel.mount(tasks).value();
    }
    waitFor(visible);
    const auto offer = candidates.front();
    PlatformAction action{{"run", "wire", offer.tool.name, R"({"id":"test"})"}, "act", offer.tool.generation};
    QByteArray expected;
    port.withService([&](PlatformToolsPort& source) {
        expected = source.fingerprint(offer, action.call.arguments);
        auto fake = offer;
        fake.tool.name = "invented";
        check(expected.size() == 64 && source.fingerprint(fake, action.call.arguments).isEmpty(), "unknown tool");
    }).value();
    bool cancelled = false;
    int fences = 0;
    unsigned seen = 0;
    auto result = std::make_shared<PlatformResult>();
    auto call = port.invoke([&](PlatformToolsPort& source) {
        return source.invoke(offer, action, {[&] { return cancelled; }, [&](const auto& digest) {
            ++fences;
            return digest == expected && name != "disk";
        }, [&](quint64 op, unsigned percent) {
            check(services->actual && op == services->actual->operation.value(), "progress identity");
            seen = percent;
        }}, result);
    });
    waitFor([&] { return bool(services->requestSeen); });
    check(!services->calls && !fences, "executed before consent");
    if (name == "retired") services->item.revision = pr::allocateOperationId();
    if (name == "cancelled") cancelled = true;
    services->answer(name != "denied");
    const bool executed = tracked || name == "allow" || name == "withhold";
    if (executed) {
        waitFor([&] { return services->calls && (!tracked || seen == 50); });
        check(services->matched && fences == 1, "wrong actor, payload or fence");
        if (tracked) {
            cancelled = true;
            waitFor([&] { return services->stops == 1; });
            check(!call.isReady(), "cancel claimed success");
        }
        services->finish(name != "tracked-stop");
    }
    waitFor([&] { return call.isReady(); });
    check(call.tryResult()->hasValue() && services->calls == int(executed), "dispatch count");
    check(services->withdrawals == int(!executed && name != "denied"), "unused approval");
    const auto state = name == "denied" ? PlatformState::Denied : name == "allow" ? PlatformState::Completed :
        name == "cancelled" || name == "tracked-stop" ? PlatformState::Cancelled :
        executed ? PlatformState::Withheld : PlatformState::Failed;
    check(result->state == state && bool(result->operation) == executed &&
          result->projection.isEmpty() == (name != "allow") && shares == int(executed && !tracked), "outcome");
    auto stopped = owner.stop();
    waitFor([&] { return stopped.isReady(); });
    check(stopped.tryResult()->value().quiescent && !port.withService([](PlatformToolsPort&) {}).hasValue(),
          "old reference survived retirement");
    auto closed = kernel.close();
    waitFor([&] { return closed.isReady(); });
    check(closed.tryResult()->value().quiescent, "resources");
}
} // namespace loom_ai::bridge::test

/** @brief 各组分别建内核，失败明确区分审批与执行。 */
int main(int argc, char** argv)
{
    using namespace loom_ai::bridge::test;
    QCoreApplication app(argc, argv);
    try {
        const auto test = app.arguments().value(1);
        if (test == "fields") fields();
        else if (test == "policy") rules();
        else if (test == "consent") for (auto n : {"denied", "allow", "withhold"}) scenario(n);
        else if (test == "withdrawal") for (auto n : {"disk", "retired", "cancelled"}) scenario(n);
        else if (test == "tracked") for (auto n : {"tracked-stop", "tracked-commit"}) scenario(n);
        else return 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}

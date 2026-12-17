/** @file tools.hpp
 * @brief 只将工作区显式准入的能力投影为模型工具，保留本地审核需要的完整输入。
 */
#pragma once
#include <loom_ai/platform_tools.hpp>
#include <loom_platform/contracts.hpp>
#include <QMap>
#include <optional>

namespace loom_ai::bridge {
namespace p = loom::platform;
namespace pr = plugin_runtime;
using namespace loom_ai::ports;

/** @brief 工作区对单个业务版本允许的效果、权限、返回字段和本机路径范围。 */
struct Rule {
    QString version;
    p::EffectKind effect;
    p::Execution execution;
    QStringList permissions, outputs;
    QString pathField, directory;
};
using Policy = QMap<QString, Rule>;

/** @brief 对目录登记与用户准入范围的配对，实例和原生目录对象不跨越 AI 契约。 */
struct Selection {
    PlatformOffer offer;
    p::Registration registration;
    Rule rule;
};

/** @brief 解析独立插件配置，空配置保持无能力可见。 */
std::optional<Policy> policy(const std::string& config);
/** @brief 根据真实登记和可选任务服务生成可审阅的能力快照。 */
std::optional<Selection> select(const Policy&, const p::Registration&, const QString& generation, bool tasks);
/** @brief 对原始调用执行严格解析，完成目录约束并按平台字段规则复核。 */
std::optional<p::Fields> parameters(const Selection&, const QByteArray& raw);
/** @brief 使用规范化的有类型值作证据，摘要不代替权限服务核对原值。 */
QByteArray digest(const p::Fields& fields);
/** @brief 只投影允许发送的字段，未开放字段时仅提供业务完成事实。 */
QString project(const Selection&, const p::Fields& output);
} // namespace loom_ai::bridge

/** @file plugin.cpp
 * @brief 工作台原生实例只提供能力桥，不持有模型、会话或业务端点。
 */
#include "bridge.hpp"
#include <plugin_runtime/module/qt_plugin.hpp>

namespace loom_ai::bridge {
/** @brief 将宿主提供的真实根上下文交给本代桥。 */
class Instance final : public QObject, public pr::module::IQtInstanceV1 {
    Q_OBJECT
    Q_INTERFACES(plugin_runtime::module::IQtInstanceV1)
public:
    /** @brief 绑定独立的结果确认窗口。 */
    Task activate(pr::Context context) override { return bridge::activate(std::move(context), confirmSharing); }
};

/** @brief 协商原生服务声明，工厂无跨实例可变状态。 */
class Factory final : public QObject, public pr::module::IQtPluginV1, public pr::module::IQtServicePluginV1 {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "org.pluginruntime.IQtPluginV1/1.0" FILE "plugin_runtime_plugin_metadata.json")
    Q_INTERFACES(plugin_runtime::module::IQtPluginV1 plugin_runtime::module::IQtServicePluginV1)
public:
    /** @brief 标识来自当前包唯一的 SDK 元数据。 */
    QStringList pluginIds() const override { return {QStringLiteral(PLUGIN_RUNTIME_QT_UI_PLUGIN_ID)}; }
    /** @brief 未知标识不能取得本桥的服务声明。 */
    pr::module::QtServices services(const QString& id) const override
    {
        if (!pluginIds().contains(id)) return {};
        return {requirements(), outputs()};
    }
    /** @brief 创建单独实例，释放权归宿主所有。 */
    QObject* create(const QString& id) override { return pluginIds().contains(id) ? new Instance : nullptr; }
};
} // namespace loom_ai::bridge
#include "plugin.moc"

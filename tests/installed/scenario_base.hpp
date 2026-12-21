/** @file scenario_base.hpp
 * @brief 用正式服务引用观察工作台会话，不在测试中替换绑定或审批服务。
 */
#pragma once
#include "installed_host.hpp"
#include "scenario.hpp"
#include "document.hpp"
#include <loom_ai/platform_tools.hpp>
#include <loom_ai/session.hpp>
#include <QApplication>
#include <QDir>
#include <QDialog>
#include <QSet>

namespace acceptance {
namespace pr = plugin_runtime;
namespace p = loom::platform;
namespace sample = plugin_runtime::sample;
using namespace loom_ai::ports;

inline constexpr char bridgeId[] = "org.loom.ai.capability.bridge";
inline constexpr char statsModule[] = "org.loom.test.stats";
inline const QString draft = QStringLiteral("private-fixture alpha beta gamma delta");

/** @brief 在已显示的工作台控件中查找目标，避免操作旧视图。 */
template<class T>
T* visible(const char* id)
{
    for (auto* top : QApplication::topLevelWidgets()) {
        if (top->isVisible() && top->objectName() == id)
            if (auto* match = qobject_cast<T*>(top)) return match;
        for (auto* child : top->findChildren<T*>(QString::fromLatin1(id)))
            if (child->isVisible()) return child;
    }
    return nullptr;
}

/** @brief 用真实模态确认窗口核实身份、参数与发送范围。 */
QDialog* approval();
void decide(QDialog*, bool approve);

/** @brief 一个独立工作区，可以重新启动进程并读取已提交的会话历史。 */
class Scenario final {
public:
    Scenario(InstalledHost&, QDir packages, QDir profile, QString mode, QString model, unsigned short port);
    /** @brief 只安装本场景需要的插件并执行业务。 */
    void run();

private:
    void install(const QString& filename, const QString& module);
    void setup();
    void observe();
    void send(const QString& prompt, bool platform = true);
    void wait(const std::function<bool()>& ready, const char* reason);
    void finish();
    void checkDocument();
    void checkPreset(bool available);
    void stats();
    void prepareExport();
    void ordinary(const pr::ServiceKey& key, QString label, bool unplug);
    void exportDraft();
    bool serviceCycle() const { return mode_ == "services" || mode_ == "services-live"; }
    void services();
    void recovered();
    void checkTrace(quint64 operation, p::Stage terminal, const QString& subject);
    sample::Gate gate() const;
    QSet<quint64> actors_;
    int reads() const;
    PlatformReceipt receipt() const;
    InstalledHost& host_;
    QDir packages_, profile_;
    QString mode_, model_, endpoint_;
    std::unique_ptr<SessionSubscription> listener_;
    SessionSnapshot state_;
    std::optional<pr::ServiceRef<sample::Document>> document_;
    std::optional<pr::ServiceRef<SessionPort>> session_;
};
} // namespace acceptance

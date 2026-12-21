/** @file restart.hpp
 * @brief 每次只审阅一个已加载的包，核对当前进程和冷启动的实际运行版本。
 */
#pragma once
#include "installed_host.hpp"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QVersionNumber>
#include <iostream>

namespace acceptance {
/** @brief 由外部驱动顺序启动两个隔离进程。使用相同工作区，不调用模型。 */
inline void checkRestart(InstalledHost& host, const QDir& packages, const QDir& next,
                         const QString& target, bool reopened)
{
    const QStringList keys{"ui", "session", "llm", "harness", "agent", "capability_bridge"};
    verify(keys.contains(target), "unexpected restart target");
    const auto path = [](const QDir& base, const QString& key) {
        return base.filePath("loom_ai_" + key + ".pluginpkg");
    };
    const auto module = [](QString key) { return "org.loom.ai." + key.replace('_', '.'); };
    if (!reopened) {
        host.install(path(packages, "llm"), module("llm"));
        host.install(path(packages, "agent"), module("agent"));
        host.install(packages.filePath("loom_platform_permission.pluginpkg"), "org.loom.platform.permission");
        host.install(packages.filePath("loom_platform_capability.pluginpkg"), "org.loom.platform.capability");
        host.install(path(packages, "capability_bridge"), module("capability_bridge"));
    }
    host.waitForBindings();
    host.showChat();
    const auto id = module(target);
    const auto check = [&](const QString& activeBeforeUpdate = {}) {
        for (const auto& key : keys) {
            const auto name = module(key);
            const auto item = host.installed(name);
            const bool pending = key == target && !activeBeforeUpdate.isEmpty();
            QFile package(path((pending || reopened) && key == target ? next : packages, key));
            verify(package.open(QIODevice::ReadOnly), "package missing during restart check");
            const auto hash = QCryptographicHash::hash(package.readAll(), QCryptographicHash::Sha256).toHex();
            const auto active = host.activeModuleVersion(name);
            std::cout << name.toStdString() << " active=" << active.toStdString()
                      << " selected=" << item.version.toStdString() << " pending=" << item.pending
                      << " archive=" << item.packageHash.toStdString() << '\n';
            verify(item.packageHash == QString::fromLatin1(hash) && item.pending == pending &&
                   item.instances == 1 && item.enablement == plugin_runtime::ui::ExtensionEnablement::Enabled &&
                   !active.isEmpty() && active == (pending ? activeBeforeUpdate : item.version),
                   "unexpected package, active generation, or restart status");
        }
    };
    check();
    if (reopened) return;
    const auto original = host.installed(id);
    const auto review = settled(host.previewPackage(path(next, target)));
    verify(review.item.id == id && review.installedHash == original.packageHash &&
           QVersionNumber::fromString(review.item.version) > QVersionNumber::fromString(original.version),
           "expected a newer package for the loaded module");
    for (const auto& peer : review.companions)
        verify(peer.reuse && !peer.download, "restart trial must reuse installed companions");
    settled(host.installReviewed(review));
    auto replay = host.installReviewed(review);
    until([&] { return replay.isReady(); }, "repeat confirmation did not settle");
    verify(!replay.tryResult()->hasValue(), "accepted a stale installation review");
    const auto staged = host.installed(id);
    verify(staged.packageHash == review.sha256 && staged.version == review.item.version,
           "installed version differs from review");
    check(original.version);
    host.showChat();
}
} // namespace acceptance

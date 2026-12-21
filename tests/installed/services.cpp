/** @file services.cpp
 * @brief 独立撤回和重新绑定每项可选服务，持续检查普通文档和 Session 原代引用。
 */
#include "scenario_base.hpp"
#include <iostream>

namespace acceptance {
void Scenario::services()
{
    const auto toggle = [&](const QString& service, bool enabled) {
        const auto id = service == "bridge" ? QString(bridgeId) : "org.loom.platform." + service;
        host_.setEnabled(id, enabled);
        host_.waitForBindings();
        checkDocument();
        checked(session_->withService([](SessionPort&) {}));
        std::cout << service.toStdString() << " enabled=" << enabled << " preserved document + session\n";
    };
    auto script = host_.service<sample::Client>(sample::scriptKey);
    checked(script.withService([](sample::Client& client) {
        const auto first = "workspace/A/show-export";
        const auto second = "workspace/B/show-export";
        verify(!client.read(first) && !client.read(second), "unexpected preference");
        client.commit({{first, 0, "hidden"}, {second, 0, "visible"}}).value();
        const auto conflict = client.commit({{first, 1, "visible"}, {second, 0, "hidden"}});
        verify(!conflict.hasValue() && conflict.error().code == pr::ErrorCode::ConfigConflict &&
               client.read(first)->bytes == "hidden" && client.read(first)->revision == 1 &&
               client.read(second)->bytes == "visible", "preferences crossed workspaces or partial transaction");
    }));
    checked(host_.service<sample::Client>(sample::menuKey).withService([](sample::Client& menu) {
        verify(!menu.read("workspace/A/show-export"), "caller namespaces collided");
    }));

    auto trace = host_.service<p::Traces>(p::traceKey);
    toggle("observability", false);
    verify(!host_.published<p::Traces>(p::traceKey) && !trace.withService([](p::Traces&) {}).hasValue(),
           "withdrawn trace still callable");
    ordinary(sample::scriptKey, "script", false);
    toggle("observability", true);
    checked(host_.service<p::Traces>(p::traceKey).withService([](p::Traces& fresh) {
        verify(fresh.recent().empty(), "trace replayed old operations");
    }));

    toggle("storage", false);
    verify(!host_.published<p::Storage>(p::storageKey) && !script.withService([](sample::Client&) {}).hasValue(),
           "old preference service survived");
    checkPreset(true);
    toggle("storage", true);
    script = host_.service<sample::Client>(sample::scriptKey);
    checked(script.withService([](sample::Client& client) {
        verify(client.read("workspace/A/show-export")->bytes == "hidden" &&
               client.read("workspace/B/show-export")->bytes == "visible", "preferences lost after rebind");
    }));

    auto original = host_.service<p::Capabilities>(p::capabilityKey);
    toggle("task", false);
    checkPreset(false);
    checked(original.withService([](p::Capabilities& directory) {
        verify(directory.list().empty(), "tracked registration active without Task");
    }));
    verify(host_.published<p::Endpoint>("sample.export"), "business endpoint stopped with Task");
    toggle("task", true);
    checkPreset(true);
    for (const auto* service : {"capability", "permission", "bridge"}) {
        auto previous = host_.service<RunToolsPort>({runToolsKey});
        toggle(service, false);
        checkPreset(false);
        verify(!host_.published<RunToolsPort>(runToolsKey) &&
               !previous.withService([](RunToolsPort&) {}).hasValue(), "old AI tool service survived withdrawal");
        if (QString(service) == "bridge") {
            send("仅回复数字 42。", false);
            finish();
            verify(state_.turns.last().answer == "42", "missing direct answer after bridge withdrawal");
            verify(gate().started == 1, "direct fallback dispatched a platform task");
        }
        toggle(service, true);
        checkPreset(true);
        verify(!previous.withService([](RunToolsPort&) {}).hasValue(), "old binding revived");
    }
    verify(!original.withService([](p::Capabilities&) {}).hasValue(), "directory reference revived");
    ordinary(sample::menuKey, "menu", false);
}
} // namespace acceptance

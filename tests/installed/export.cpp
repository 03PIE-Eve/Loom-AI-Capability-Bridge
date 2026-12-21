/** @file export.cpp
 * @brief 三个真实安装的主体各自批准并调用同一个受管导出端点，核对文件、进度与终态。
 */
#include "scenario_base.hpp"
#include <QFile>
#include <QLabel>
#include <QPlainTextEdit>
#include <QTimer>
#include <qt_windows.h>
#include <cstdlib>
#include <iostream>

namespace acceptance {
namespace {
/** @brief 文件内容只在本机核对，不交给模型。 */
bool committed(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) && file.readAll() == draft.toUtf8();
}

/** @brief 审批必须同时展示来自工作区的主体、写权限与完整落盘目标。 */
void review(const QString& subject, const QString& path)
{
    auto* details = approval()->findChild<QPlainTextEdit*>();
    verify(details && details->isReadOnly() && details->toPlainText().contains(subject) &&
        details->toPlainText().contains(sample::exportId) && details->toPlainText().contains("file.write") &&
        details->toPlainText().contains(path), "export approval scope changed");
    std::cout << "review=" << subject.toStdString() << " "
              << details->toPlainText().section('\n', 1, 1).toStdString() << '\n';
    decide(approval(), true);
}
} // namespace

void Scenario::prepareExport()
{
    install("loom_platform_task", "org.loom.platform.task");
    install("loom_platform_observability", "org.loom.platform.observability");
    install("sample_export", "org.loom.test.export");
    if (mode_ == "export" || serviceCycle()) {
        install("loom_platform_storage", "org.loom.platform.storage");
        install("sample_menu", "org.loom.test.menu");
        install("sample_script", "org.loom.test.script");
    }
    verify(profile_.mkpath("authorized"), "cannot create test export directory");
    install("loom_ai_capability_bridge", bridgeId);
    checkPreset(false);
    const QJsonObject rule{{"id", sample::exportId}, {"version", "1.0.0"}, {"effect", "write"},
        {"execution", "tracked"}, {"permissions", QJsonArray{"file.write"}}, {"outputs", QJsonArray{}},
        {"pathField", "path"}, {"directory", profile_.filePath("authorized")}};
    host_.configureEntry("loom.ai.capability.bridge", {{"capabilities", QJsonArray{rule}}});
    checkPreset(true);
    checkDocument();
}

sample::Gate Scenario::gate() const
{
    sample::Gate copy;
    checked(host_.service<sample::Gate>(sample::gateKey).withService([&](const auto& control) { copy = control; }));
    return copy;
}

void Scenario::checkTrace(quint64 operation, p::Stage terminal, const QString& subject)
{
    quint64 actor = 0;
    bool started = false, ended = false;
    until([&] {
        checked(host_.service<p::Traces>(p::traceKey).withService([&](const auto& trace) {
            for (const auto& event : trace.recent()) {
                if (event.operation.value() != operation) continue;
                verify(event.capability == sample::exportId &&
                       (!actor || actor == event.actor.instance.value()), "operation crossed owners");
                actor = event.actor.instance.value();
                if (event.stage == p::Stage::Started) started = true;
                if (event.stage == terminal) ended = true;
            }
        }));
        return started && ended;
    }, "missing trace");
    verify(actor && !actors_.contains(actor), "shared caller identity");
    actors_.insert(actor);
    std::cout << "trace subject=" << subject.toStdString() << " actor=" << actor << " operation=" << operation << '\n';
}

void Scenario::ordinary(const pr::ServiceKey& key, QString label, bool unplug)
{
    const auto client = host_.service<sample::Client>(key);
    auto grant = std::make_shared<pr::OperationId>();
    const auto file = profile_.filePath(label + ".txt");
    p::Fields input{{"path", file.toStdString()}};
    const auto request = client.invoke([&](sample::Client& c) { return c.request(input, grant); });
    until([] { return approval(); }, "ordinary approval not shown");
    review("org.loom.test." + label, file);
    settled(request);
    const auto before = gate();
    auto receipt = std::make_shared<p::Receipt>();
    auto running = client.invoke([&](sample::Client& c) { return c.submit(input, *grant, receipt); });
    until([&] { return receipt->operation.valid() && gate().started == before.started + 1; }, "export not started");
    checked(client.withService([&](sample::Client& c) {
        const auto state = c.inspect(receipt->operation);
        verify(state.state == p::JobState::Running && state.percent == 50, "wrong progress");
    }));
    if (unplug) {
        host_.setEnabled(bridgeId, false);
        checkPreset(false);
        verify(!running.isReady() && !host_.published<RunToolsPort>(runToolsKey), "bridge owned ordinary operation");
    }
    verify(!QFile::exists(file), "uncommitted file visible");
    gate().finish();
    settled(running);
    verify(committed(file) && receipt->result == input && gate().committed == before.committed + 1,
           "ordinary commit mismatch");
    if (host_.published<p::Traces>(p::traceKey)) checkTrace(receipt->operation.value(), p::Stage::Completed, label);
    if (unplug) {
        host_.setEnabled(bridgeId, true);
        checkPreset(true);
    }
    checkDocument();
}

void Scenario::exportDraft()
{
    if (mode_ == "export") {
        ordinary(sample::menuKey, "menu", true);
        ordinary(sample::scriptKey, "script", false);
    }
    const auto before = gate();
    const auto file = profile_.filePath("authorized/report.txt");
    send("Call the only provided function now with the JSON arguments {\"path\":\"report.txt\"} to export the current document. "
         "When the result confirms completion reply only OK.");
    wait([] { return approval(); }, "no export consent");
    verify(gate().started == before.started, "export before confirmation");
    review("org.loom.ai.capability.bridge/loom.ai.capability.bridge", file);
    wait([&] {
        const auto started = gate().started;
        verify(started <= before.started + 1, "duplicate export dispatch");
        return started == before.started + 1;
    }, "approved export was not dispatched");
    wait([&] {
        if (state_.turns.isEmpty()) return false;
        for (const auto& event : state_.turns.last().events)
            if (event.kind == "progress" && event.text.contains("50%")) return true;
        return false;
    }, "Session did not receive 50% progress");
    wait([&] {
        auto* page = host_.chat();
        if (!page) return false;
        for (const auto* label : page->findChildren<QLabel*>("LoomAiTurnStatus"))
            if (label->isVisible() && label->text().contains("50%")) return true;
        return false;
    }, "50% was not displayed by the start drawer");
    verify(gate().started == before.started + 1, "duplicate export at 50%");
    std::cout << "progress run=" << state_.turns.last().runId.toStdString()
              << " started=1 session=50% drawer=50%\n";
    const bool live = mode_ == "export-live";
    const auto inFlight = live ? PlatformReceipt{} : receipt();
    if (!live) verify(inFlight.state == PlatformState::Dispatching && inFlight.operation, "missing dispatch receipt");
    verify(!QFile::exists(file), "premature commit");
    if (mode_ == "crash-dispatched") std::_Exit(81);
    auto cancel = [&] {
        const auto id = state_.turns.last().runId;
        settled(session_->invoke([&](SessionPort& service) { return service.cancel(id); }));
    };
    if (mode_ == "export-cancel") {
        cancel();
        until([&] { return gate().stopping(); }, "Task cancellation was not forwarded");
        verify(!QFile::exists(file) && state_.turns.last().running, "premature cancellation");
    }
    gate().finish();
    if (mode_ == "export-cancel") {
        finish();
        verify(!QFile::exists(file) && gate().committed == before.committed && state_.turns.last().cancelled &&
               receipt().state == PlatformState::Cancelled, "cancellation committed a file");
        checkTrace(inFlight.operation, p::Stage::Cancelled, "agent");
        return;
    }
    wait([] { return visible<QDialog>("LoomPlatformShare"); }, "no export result consent");
    auto* dialog = visible<QDialog>("LoomPlatformShare");
    verify(committed(file) && gate().committed == before.committed + 1 &&
           dialog->findChild<QPlainTextEdit*>()->toPlainText() == R"({"completed":true})", "private path in result");
    if (mode_ == "crash-committed") std::_Exit(82);
    if (mode_ == "crash-receipt") {
        const QDir actions(profile_.filePath("actions"));
        const auto records = actions.entryList({"*.json"}, QDir::Files);
        verify(records.size() == 1, "expected one journal");
        const auto path = actions.filePath(records.first()).toStdWString();
        const auto lock = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        verify(lock != INVALID_HANDLE_VALUE, "cannot inject receipt write failure");
        decide(dialog, true);
        finish();
        verify(receipt().state == PlatformState::Reconcile && state_.turns.last().answer.isEmpty(),
               "uncommitted receipt disclosed output");
        CloseHandle(lock);
        std::_Exit(83);
    }
    if (mode_ == "export-late") cancel();
    else decide(dialog, true);
    finish();
    if (mode_ == "export-late") {
        verify(receipt().state == PlatformState::Withheld && state_.turns.last().cancelled,
               "late cancellation hid committed effect");
    } else {
        verify(state_.turns.last().answer.contains("OK") && state_.turns.last().error.isEmpty() &&
               (live || receipt().state == PlatformState::Completed), "no authorized export answer");
    }
    verify(gate().started == before.started + 1 && gate().committed == before.committed + 1 && committed(file),
           "wrong number of commits");
    if (!live) checkTrace(inFlight.operation, p::Stage::Completed, "agent");
    std::cout << "exports=" << gate().started << " commits=" << gate().committed << " 50% observed\n";
}

void Scenario::recovered()
{
    observe();
    checkPreset(true);
    until([&] { return state_.sessions.size() == 1; }, "previous history missing");
    const auto id = state_.sessions.front().id;
    settled(session_->invoke([&](SessionPort& service) { return service.command({SessionAction::Select, id, {}}); }));
    until([&] { return state_.turns.size() == 1 && !state_.turns.first().running; }, "history not settled");
    const auto item = receipt();
    verify(item.state == PlatformState::Reconcile && item.operation && state_.turns.first().error.contains("核实") &&
           !gate().started && !approval(), "interrupted export was resumed or marked complete");
    const auto file = profile_.filePath("authorized/report.txt");
    verify(!QFile::exists(file) || committed(file), "damaged file");
    std::cout << "reopened run=" << item.runId.toStdString() << " operation=" << item.operation
              << " replay=0 files=" << QFile::exists(file) << '\n';
}
} // namespace acceptance

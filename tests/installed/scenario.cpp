/** @file scenario.cpp
 * @brief 以真实开始页发起运行，核对目录、原生审批、工具结果和文档所有权。
 */
#include "scenario_base.hpp"
#include "start/p2_cases.hpp"
#include <loom_ai/gateway.hpp>
#include <QAbstractButton>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <iostream>

namespace acceptance {
namespace {
/** @brief 只点击实际可见且启用的控件。 */
void click(const char* id)
{
    QAbstractButton* button = nullptr;
    until([&] { button = visible<QAbstractButton>(id); return button && button->isEnabled(); }, id);
    button->click();
}
} // namespace

QDialog* approval()
{
    for (auto* top : QApplication::topLevelWidgets())
        if (top->isVisible() && top->windowTitle() == "Allow this action once?") return qobject_cast<QDialog*>(top);
    return nullptr;
}

void decide(QDialog* dialog, bool approve)
{
    verify(dialog, "no confirmation window");
    auto* buttons = dialog->findChild<QDialogButtonBox*>();
    verify(buttons && buttons->button(QDialogButtonBox::Cancel)->isDefault(), "approval must be opt-in");
    buttons->button(approve ? QDialogButtonBox::Yes : QDialogButtonBox::Cancel)->click();
}

Scenario::Scenario(InstalledHost& host, QDir packages, QDir profile, QString mode, QString model, unsigned short port)
    : host_(host), packages_(std::move(packages)), profile_(std::move(profile)), mode_(std::move(mode)),
      model_(std::move(model)), endpoint_(QString("http://127.0.0.1:%1/v1/chat/completions").arg(port)) {}

void Scenario::install(const QString& file, const QString& module)
{
    host_.install(packages_.filePath(file + ".pluginpkg"), module);
    host_.waitForBindings();
}

void Scenario::observe()
{
    host_.showChat();
    session_ = host_.service<SessionPort>({sessionKey});
    checked(session_->withService([&](SessionPort& port) {
        listener_ = port.subscribe([this](const SessionSnapshot& state) { state_ = state; });
    }));
    verify(bool(listener_), "no session observer");
    until([&] { return state_.agentAvailable; }, "did not bind installed Agent");
}

void Scenario::checkPreset(bool ready)
{
    until([&] {
        const bool visible = std::any_of(state_.presets.cbegin(), state_.presets.cend(),
            [](const auto& item) { return item.id == platformPreset; });
        return visible == ready;
    }, ready ? "platform mode missing" : "platform mode survived withdrawal");
}

void Scenario::setup()
{
    install("sample_document", "org.loom.test.document");
    document_ = host_.service<sample::Document>(sample::documentKey);
    checked(document_->withService([](sample::Document& doc) { doc.draft = draft; }));
    installChat(host_, packages_, true);
    host_.configureHistory(profile_.filePath("history"));
    install("loom_ai_agent", "org.loom.ai.agent");
    host_.configureEntry("loom.ai.harness", {{"journalDir", profile_.filePath("actions")}});
    observe();
    checkPreset(false);
    click("LoomAiModel");
    until([] { return visible<QLineEdit>("LoomAiModelId") != nullptr; }, "model settings not open");
    visible<QLineEdit>("LoomAiEndpoint")->setText(endpoint_);
    visible<QLineEdit>("LoomAiModelId")->setText(model_);
    click("LoomAiSaveModel");
    until([] { return !visible<QDialog>("LoomAiModelSettings"); }, "model settings not saved");
    checked(host_.service<GatewayPort>(gatewayKey).withService([&](GatewayPort& gateway) {
        const auto route = gateway.current();
        verify(!route.hasCredential && route.model == model_ && route.endpoint == endpoint_, "unexpected route");
    }));
    install("loom_platform_permission", "org.loom.platform.permission");
    install("loom_platform_capability", "org.loom.platform.capability");
    if (mode_.startsWith("export") || mode_.startsWith("crash") || mode_ == "services")
        return prepareExport();
    install("sample_stats", statsModule);
    checkPreset(false);
    install("loom_ai_capability_bridge", bridgeId);
    checkPreset(false);
    QJsonArray rules{QJsonObject{{"id", sample::statsId}, {"version", "1.0.0"}, {"effect", "read"},
        {"execution", "direct"}, {"permissions", QJsonArray{"document.read"}}, {"outputs", QJsonArray{"words"}}}};
    host_.configureEntry("loom.ai.capability.bridge", {{"capabilities", rules}});
    checkPreset(true);
    checkDocument();
    for (auto id : {"org.loom.ai.tool.files", "org.loom.ai.tool.materials", "org.loom.ai.compaction"})
        verify(!host_.hasExtension(id), "unexpected companion");
}

void Scenario::checkDocument()
{
    checked(document_->withService([](const sample::Document& doc) {
        verify(doc.draft == draft, "document draft changed");
    }));
}

void Scenario::wait(const std::function<bool()>& ready, const char* reason)
{
    until([&] {
        if (!state_.error.isEmpty()) throw std::runtime_error(state_.error.toStdString());
        if (auto* label = visible<QLabel>("LoomAiError"); label && !label->text().isEmpty())
            throw std::runtime_error(label->text().toStdString());
        if (ready()) return true;
        if (!state_.turns.isEmpty() && !state_.turns.last().running && !state_.turns.last().error.isEmpty())
            throw std::runtime_error(state_.turns.last().error.toStdString());
        return false;
    }, reason, mode_.endsWith("live") ? 100000 : 13000);
}

void Scenario::send(const QString& prompt, bool platform)
{
    if (platform) {
        click("LoomAiMore");
        until([] { return visible<QMenu>("LoomAiActions"); }, "actions unavailable");
        auto* menu = visible<QMenu>("LoomAiActions");
        auto* presets = menu->findChild<QMenu*>("LoomAiPresets");
        QAction* choice = nullptr;
        if (presets) for (auto* item : presets->actions()) if (item->data() == platformPreset) choice = item;
        verify(choice && choice->isEnabled(), "start drawer did not offer platform mode");
        choice->trigger();
        menu->close();
    }
    auto* editor = visible<QPlainTextEdit>("LoomAiComposer");
    verify(editor, "composer missing");
    editor->setPlainText(prompt);
    const auto previous = state_.turns.isEmpty() ? QString{} : state_.turns.last().runId;
    click("LoomAiSend");
    until([&] {
        return !state_.turns.isEmpty() && state_.turns.last().runId != previous && state_.turns.last().prompt == prompt;
    }, "turn not admitted");
    verify(state_.turns.last().agent == platform &&
        state_.turns.last().presetId == (platform ? QString(platformPreset) : QString{}), "wrong run mode");
}

void Scenario::finish()
{
    wait([&] { return !state_.turns.isEmpty() && !state_.turns.last().running; }, "turn never settled");
    const auto& turn = state_.turns.last();
    std::cout << "run=" << turn.runId.toStdString() << " cancelled=" << turn.cancelled
              << " failed=" << !turn.error.isEmpty() << " tokens=" << turn.inputTokens << "/" << turn.outputTokens << '\n';
    verify(turn.references.isEmpty() && turn.materialName.isEmpty() && turn.pendingActionId.isEmpty(),
           "platform used a material grant");
}

int Scenario::reads() const
{
    int count = 0;
    checked(host_.service<sample::Statistics>(sample::statisticsKey).withService([&](const auto& data) {
        count = data.calls;
    }));
    return count;
}

PlatformReceipt Scenario::receipt() const
{
    PlatformReceipt result;
    checked(host_.service<RunToolsPort>({runToolsKey}).withService([&](const auto& port) {
        result = port.receipt(state_.turns.last().runId, "wire-1");
    }));
    return result;
}

void Scenario::stats()
{
    verify(!host_.hasExtension("org.loom.platform.task") && !host_.published<p::Tasks>(p::taskKey), "unexpected Task");
    const QString prompt = "Call the document.stats tool with {} once to count the words in the open document. "
                           "After you get the result, answer with the number only.";
    send(prompt);
    if (mode_ == "invalid" || mode_ == "unlisted") {
        finish();
        verify(!state_.turns.last().error.isEmpty() && !reads() && !approval(), "invalid action not rejected");
        return;
    }
    wait([] { return approval(); }, "approval was not shown");
    auto* details = approval()->findChild<QPlainTextEdit*>();
    verify(details && details->toPlainText().contains("org.loom.ai.capability.bridge/loom.ai.capability.bridge") &&
           details->toPlainText().contains("document.stats") && details->toPlainText().contains("document.read") &&
           !reads(), "wrong approval origin or premature execution");
    std::cout << details->toPlainText().section('\n', 1, 2).toStdString() << '\n';
    if (mode_ == "detached") {
        host_.disableEntry("loom.ai.capability.bridge");
        until([] { return !approval(); }, "dialog survived bridge shutdown");
        checkPreset(false);
        finish();
        verify(!reads(), "action ran when bridge retired");
        return;
    }
    if (mode_ == "cancelled") click("LoomAiStop");
    if (mode_ == "reissued") {
        host_.setEnabled(statsModule, false);
        checkPreset(false);
        host_.setEnabled(statsModule, true);
        checkPreset(true);
    }
    decide(approval(), mode_ != "denied");
    if (mode_ == "denied" || mode_ == "cancelled" || mode_ == "reissued") {
        finish();
        verify(!reads() && !visible<QDialog>("LoomPlatformShare") &&
               (state_.turns.last().cancelled || !state_.turns.last().error.isEmpty()), "late approval had an effect");
        const auto item = receipt();
        verify(!item.operation && item.state == (mode_ == "denied" ? PlatformState::Denied :
               mode_ == "cancelled" ? PlatformState::Cancelled : PlatformState::Failed), "wrong negative receipt");
        if (mode_ != "reissued") return;
        send(prompt);
        wait([] { return approval(); }, "new revision was not reviewed");
        const auto next = receipt();
        verify(!reads() && next.state == PlatformState::Awaiting && next.runId != item.runId &&
               next.generation != item.generation && next.revision != item.revision, "reused retired grant or tool");
        decide(approval(), true);
    }
    wait([] { return visible<QDialog>("LoomPlatformShare"); }, "missing separate result consent");
    auto* share = visible<QDialog>("LoomPlatformShare");
    verify(share->findChild<QPlainTextEdit*>()->toPlainText() == R"({"words":5})" && reads() == 1,
           "result was not the permitted projection");
    decide(share, mode_ != "withhold");
    finish();
    const auto& turn = state_.turns.last();
    verify(reads() == 1 && state_.turns.size() == (mode_ == "reissued" ? 2 : 1), "duplicate endpoint or history");
    if (mode_ == "withhold") {
        verify(receipt().state == PlatformState::Withheld && !turn.error.isEmpty() && turn.answer.isEmpty(),
               "declined disclosure still shared");
        return;
    }
    verify(turn.error.isEmpty() && !turn.cancelled && turn.answer.contains("5") && !state_.historyApproval.isEmpty(),
           "missing verified answer or private history scope");
    if (mode_ != "live") verify(receipt().state == PlatformState::Completed, "missing terminal receipt");
    std::cout << "document.stats endpoint=1 words=5 history=" << state_.turns.size() << '\n';
}

void Scenario::run()
{
    if (mode_ == "reopen") {
        recovered();
    } else {
        setup();
        if (mode_ == "services") services();
        else if (mode_.startsWith("export") || mode_.startsWith("crash")) exportDraft();
        else stats();
        checkDocument();
    }
    listener_.reset();
    std::cout << mode_.toStdString() << " passed, document retained\n";
}
} // namespace acceptance

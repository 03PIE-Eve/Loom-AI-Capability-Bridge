/** @file bridge.cpp
 * @brief 在审批、派发及完成时核对同一目录修订，异步租约持续到业务与分享真正结束。
 */
#include "bridge.hpp"
#include <QTimer>
#include <QUuid>

namespace loom_ai::bridge {
namespace {
/** @brief 任务服务仅对受管能力生效，子实例退役后不影响普通调用。 */
struct Tracking {
    pr::Context child;
    pr::ServiceRef<p::Tasks> tasks;
};

/** @brief 同一根代持有的真实业务身份、准入范围与依赖。 */
struct Binding {
    pr::Context actor;
    pr::ServiceRef<p::Capabilities> directory;
    pr::ServiceRef<p::Consent> consent;
    Policy rules;
    Review review;
    QString generation = QUuid::createUuid().toString(QUuid::WithoutBraces);
    std::optional<Tracking> tracking;

    /** @brief 新发布只参与下一次发现，根上下文失效时立即停止展示。 */
    QVector<Selection> selections() const
    {
        QVector<Selection> result;
        if (!actor.identity().hasValue()) return result;
        const bool managed = tracking && tracking->child.identity().hasValue();
        const auto read = directory.withService([&](p::Capabilities& service) {
            for (const auto& entry : service.list()) {
                auto selected = select(rules, entry, generation, managed);
                if (selected) result.append(std::move(*selected));
            }
        });
        if (!read.hasValue()) return {};
        return result;
    }

    /** @brief 目录修订、桥代次及展示给模型的描述必须与冻结时一致。 */
    std::optional<Selection> resolve(const PlatformOffer& offer) const
    {
        for (const auto& choice : selections())
            if (samePlatformOffer(choice.offer, offer)) return choice;
        return {};
    }
};

/** @brief 每次批准与业务回执单独持有。不会将操作号、批准或明文保存在公共服务中。 */
class Invocation final : public std::enable_shared_from_this<Invocation> {
public:
    /** @brief 审批快照一直保留到调用完成，复核时使用完整有类型字段。 */
    Invocation(std::shared_ptr<Binding> binding, Selection selected, QByteArray raw, PlatformHooks hooks,
               std::shared_ptr<PlatformResult> result)
        : binding_(std::move(binding)), selected_(std::move(selected)), raw_(std::move(raw)),
          hooks_(std::move(hooks)), result_(std::move(result)) {}

    /** @brief 不接受失效修订或非规范输入。只有平台服务可以签发本次批准。 */
    Task start()
    {
        const auto input = parameters(selected_, raw_);
        if (input && !cancelled()) {
            const auto prepared = binding_->directory.withService([&](p::Capabilities& directory) {
                auto proposal = directory.prepare(binding_->actor, selected_.registration.descriptor.id, *input);
                if (proposal.hasValue() && proposal.value().capability.revision == selected_.registration.revision &&
                    proposal.value().capability.descriptor == selected_.registration.descriptor &&
                    proposal.value().input == *input) proposal_ = proposal.value();
            });
            if (prepared.hasValue() && proposal_) {
                auto approval = binding_->consent.invoke([&](p::Consent& consent) {
                    return consent.request(binding_->actor, *proposal_, grant_);
                });
                wait(std::move(approval), false);
                return done_.task();
            }
        }
        finish(cancelled() ? PlatformState::Cancelled : PlatformState::Failed);
        return done_.task();
    }

private:
    /** @brief 停用或已取消时禁止进入下一阶段，派发后仍须等待真实完成。 */
    bool cancelled() const { return !binding_->actor.identity().hasValue() || hooks_.cancelled(); }

    /** @brief 只有未核销的批准可撤回。退役时账本另有根代清理保证。 */
    void withdraw()
    {
        if (grant_->valid()) (void)binding_->consent.withService([&](p::Consent& consent) {
            consent.withdraw(binding_->actor, *grant_);
        });
    }

    /** @brief 进度归平台任务，用户的停止请求不能提前替代业务终态。 */
    void progress()
    {
        const auto id = receipt_->operation;
        if (!id.valid()) return;
        unsigned percent = 0;
        if (selected_.offer.tracked && binding_->tracking) {
            (void)binding_->tracking->tasks.withService([&](p::Tasks& tasks) {
                if (cancelled() && !cancelSent_) cancelSent_ = tasks.cancel(binding_->actor, id);
                if (auto status = tasks.inspect(binding_->actor, id)) percent = status->percent;
            });
        }
        if (lastPercent_ != percent) {
            lastPercent_ = percent;
            hooks_.progress(id.value(), percent);
        }
    }

    /** @brief 仅在工作台所属线程观察异步完成，保留服务租约，避免阻塞审批界面。 */
    void wait(Task task, bool dispatched)
    {
        if (dispatched) progress();
        if (!task.isReady()) {
            QTimer::singleShot(15, [self = shared_from_this(), task, dispatched] { self->wait(task, dispatched); });
            return;
        }
        const auto result = task.tryResult();
        if (dispatched) return complete(*result);
        if (!result->hasValue() || !grant_->valid() || cancelled()) {
            withdraw();
            return finish(cancelled() ? PlatformState::Cancelled : PlatformState::Denied);
        }
        const auto current = binding_->resolve(selected_.offer);
        if (!current || parameters(*current, raw_) != proposal_->input ||
            !hooks_.beforeDispatch(digest(proposal_->input)) || cancelled()) {
            withdraw();
            return finish(cancelled() ? PlatformState::Cancelled : PlatformState::Failed);
        }
        auto call = binding_->directory.invoke([&](p::Capabilities& service) {
            return service.call(binding_->actor, selected_.registration.descriptor.id, proposal_->input, *grant_, receipt_);
        });
        wait(std::move(call), true);
    }

    /** @brief 业务成功和披露同意分开结算。后来的取消只限制披露，不能覆盖提交。 */
    void complete(const pr::Result<void>& outcome)
    {
        if (!outcome.hasValue()) {
            withdraw();
            return finish(outcome.error().code == pr::ErrorCode::OperationCancelled
                ? PlatformState::Cancelled : PlatformState::Reconcile);
        }
        const auto text = project(selected_, receipt_->result);
        if (!receipt_->operation.valid() || text.isEmpty()) return finish(PlatformState::Reconcile);
        if (cancelled() || !binding_->resolve(selected_.offer)) return finish(PlatformState::Withheld);
        auto stop = [self = shared_from_this()] {
            return self->cancelled() || !self->binding_->resolve(self->selected_.offer);
        };
        binding_->review(selected_.offer.capability, text, stop, [self = shared_from_this(), stop, text](bool allow) {
            if (self->done_.task().isReady()) return;
            const bool share = allow && !stop();
            if (share) self->result_->projection = text;
            self->finish(share ? PlatformState::Completed : PlatformState::Withheld);
        });
    }

    /** @brief 终态写入后再释放服务租约。 */
    void finish(PlatformState state)
    {
        result_->state = state;
        result_->operation = receipt_->operation.value();
        done_.resolve();
    }

    std::shared_ptr<Binding> binding_;
    Selection selected_;
    QByteArray raw_;
    PlatformHooks hooks_;
    std::shared_ptr<PlatformResult> result_;
    pr::Promise<void> done_;
    std::optional<p::Proposal> proposal_;
    std::shared_ptr<pr::OperationId> grant_ = std::make_shared<pr::OperationId>();
    std::shared_ptr<p::Receipt> receipt_ = std::make_shared<p::Receipt>();
    unsigned lastPercent_ = 101;
    bool cancelSent_ = false;
};

/** @brief 服务入口只接受 Harness 本轮已经登记的工具描述。 */
class Bridge final : public PlatformToolsPort {
public:
    /** @brief 绑定单个插件实例。 */
    explicit Bridge(std::shared_ptr<Binding> binding) : binding_(std::move(binding)) {}

    /** @brief 未获准或缺少任务服务的受管项不进入候选。 */
    QVector<PlatformOffer> offers() const override
    {
        QVector<PlatformOffer> result;
        for (const auto& choice : binding_->selections()) result.append(choice.offer);
        return result;
    }

    /** @brief 摘要用于比对，实际调用仍将复核完整参数。 */
    QByteArray fingerprint(const PlatformOffer& offer, const QByteArray& arguments) const override
    {
        const auto selected = binding_->resolve(offer);
        if (!selected) return {};
        const auto input = parameters(*selected, arguments);
        return input ? digest(*input) : QByteArray{};
    }

    /** @brief 拒绝未显示或已退役的工具及不完整的派发约束。 */
    Task invoke(PlatformOffer offer, PlatformAction action, PlatformHooks hooks, std::shared_ptr<PlatformResult> result) override
    {
        auto choice = binding_->resolve(offer);
        if (!choice || !result || action.generation != offer.tool.generation || action.call.name != offer.tool.name ||
            action.actionId.isEmpty() || action.call.runId.isEmpty() || action.call.wireCallId.isEmpty() ||
            !hooks.cancelled || !hooks.beforeDispatch || !hooks.progress)
            return pr::failedTask(pr::makeError(pr::ErrorCode::InvalidArgument, "invalid platform action"));
        *result = {};
        return std::make_shared<Invocation>(binding_, std::move(*choice), std::move(action.call.arguments),
                                            std::move(hooks), std::move(result))->start();
    }
private:
    std::shared_ptr<Binding> binding_;
};
} // namespace

Task activate(pr::Context root, Review review)
{
    auto rules = policy(root.config());
    if (!rules || !review)
        return pr::failedTask(pr::makeError(pr::ErrorCode::InvalidArgument, "invalid capability policy"));
    auto directory = root.consume<p::Capabilities>(p::capabilityKey);
    if (!directory.hasValue()) return pr::failedTask(directory.error());
    auto consent = root.consume<p::Consent>(p::consentKey);
    if (!consent.hasValue()) return pr::failedTask(consent.error());
    auto binding = std::make_shared<Binding>(Binding{root, directory.value(), consent.value(), *rules, std::move(review)});
    auto child = root.inject(pr::Runtime([binding](pr::Context ctx) {
        auto tasks = ctx.consume<p::Tasks>(p::taskKey);
        if (!tasks.hasValue()) return pr::failedTask(tasks.error());
        binding->tracking = Tracking{ctx, tasks.value()};
        return pr::completedTask();
    }, {pr::ServiceRequirement::of<p::Tasks>(p::taskKey)}));
    if (!child.hasValue()) return pr::failedTask(child.error());
    auto published = root.provide<PlatformToolsPort>({platformToolsKey}, std::make_shared<Bridge>(std::move(binding)));
    return published.hasValue() ? pr::completedTask() : pr::failedTask(published.error());
}

std::vector<pr::ServiceRequirement> requirements()
{
    return {pr::ServiceRequirement::of<p::Capabilities>(p::capabilityKey),
            pr::ServiceRequirement::of<p::Consent>(p::consentKey)};
}

std::vector<pr::ServiceOutput> outputs()
{
    return {pr::ServiceOutput::of<PlatformToolsPort>({platformToolsKey})};
}
} // namespace loom_ai::bridge

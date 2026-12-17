/** @file fixture.hpp
 * @brief 以公开 P1 契约控制批准时序、发布修订与提交结果，不引入业务实现依赖。
 */
#pragma once
#include "bridge.hpp"
#include <plugin_runtime/kernel.hpp>
#include <plugin_runtime/qt/scheduler.hpp>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <stdexcept>

namespace loom_ai::bridge::test {
/** @brief 测试失败直接报告未满足的事实。 */
inline void check(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

/** @brief 等待服务依赖和异步租约完成。 */
template<class Predicate>
void waitFor(Predicate ready)
{
    QElapsedTimer timer;
    timer.start();
    while (!ready()) {
        check(timer.elapsed() < 4000, "timeout");
        QCoreApplication::processEvents();
    }
}

inline constexpr auto config = R"({"capabilities":[{"id":"document.stats","version":"1.0.0","effect":"read",)"
    R"("execution":"direct","permissions":["document.read"],"outputs":["words"]}]})";

/** @brief 覆盖旧原型的四类标量，另外返回一个不能分享的私有字段。 */
inline p::Registration entry()
{
    return {{"document.stats", {1, 0, 0}, "Count words",
        {{"id"}, {"page", p::FieldType::Integer, false}, {"scale", p::FieldType::Number, false},
         {"preview", p::FieldType::Boolean, false}},
        {{"words", p::FieldType::Integer}, {"hidden"}}, p::EffectKind::Read, {"document.read"}},
        pr::allocateOperationId()};
}

/** @brief 使用受控的目录、授权和任务替身，独立记录调用数与完整参数。 */
struct Services final : p::Capabilities, p::Consent, p::Tasks {
    p::Registration item = entry();
    std::optional<p::Proposal> requestSeen;
    std::shared_ptr<pr::OperationId> issued;
    std::shared_ptr<p::Receipt> actual;
    pr::Promise<void> approval, outcome;
    int calls = 0, withdrawals = 0, stops = 0;
    bool matched = false;

    /** @brief 模拟用户稍后回复，拒绝时不产生批准编号。 */
    void answer(bool yes)
    {
        if (yes) {
            *issued = pr::allocateOperationId();
            approval.resolve();
        } else approval.reject(pr::makeError(pr::ErrorCode::InvalidArgument, "refused"));
    }

    /** @brief 模拟提交或在 50% 停止。 */
    void finish(bool committed)
    {
        if (committed) {
            actual->result = {{"words", std::int64_t(17)}, {"hidden", std::string("private")}};
            outcome.resolve();
        } else outcome.reject(pr::makeError(pr::ErrorCode::OperationCancelled, "cancelled"));
    }

    /** @brief 仅返回当前一代。 */
    std::vector<p::Registration> list() const override { return {item}; }

    /** @brief 记录审批完整参数和真实主体。 */
    pr::Result<p::Proposal> prepare(const pr::Context& actor, const std::string&, p::Fields input) const override
    {
        return pr::Result<p::Proposal>::success({actor.identity().value(), item, std::move(input)});
    }

    /** @brief 捕获审批后的受管调用以复核参数。 */
    Task call(pr::Context actor, std::string id, p::Fields input, pr::OperationId grant,
              std::shared_ptr<p::Receipt> receipt) override
    {
        ++calls;
        matched = requestSeen && actor.identity().value().instance == requestSeen->actor.instance &&
            id == item.descriptor.id && input == requestSeen->input && issued && *issued == grant && grant.valid();
        actual = std::move(receipt);
        actual->operation = pr::allocateOperationId();
        return outcome.task();
    }

    /** @brief 授权等待由用例控制。 */
    Task request(pr::Context, p::Proposal proposal, std::shared_ptr<pr::OperationId> grant) override
    {
        requestSeen = std::move(proposal);
        issued = std::move(grant);
        return approval.task();
    }

    /** @brief 只能撤回未使用的本次批准。 */
    bool withdraw(const pr::Context&, pr::OperationId grant) override
    {
        if (calls || !issued || *issued != grant) return false;
        ++withdrawals;
        return true;
    }

    /** @brief 暂停在一半等待测试取消。 */
    std::optional<p::JobSnapshot> inspect(const pr::Context&, pr::OperationId id) const override
    {
        if (actual && actual->operation == id) return p::JobSnapshot{id, p::JobState::Running, 50};
        return {};
    }

    /** @brief 记录意图，不提前交付结果。 */
    bool cancel(const pr::Context&, pr::OperationId id) override
    {
        if (!actual || actual->operation != id) return false;
        ++stops;
        return true;
    }

    /** @brief 这三项仅由普通业务服务使用，桥不能发起。 */
    pr::Result<p::Job> begin(const pr::Context&, pr::OperationId) override { throw std::logic_error("unexpected job"); }
    pr::Result<void> publish(pr::Context, p::CapabilityDescriptor, pr::ServiceRef<p::Endpoint>) override
    {
        throw std::logic_error("unexpected publication");
    }
    pr::Result<pr::EffectToken> observe(const pr::Context&, std::function<void(const p::TraceRecord&)>) override
    {
        throw std::logic_error("unexpected observer");
    }
};
} // namespace loom_ai::bridge::test

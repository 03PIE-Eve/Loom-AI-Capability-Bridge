/** @file bridge.hpp
 * @brief 执行批准归平台，结果披露归桥。原生插件与测试共用相同的激活和声明。
 */
#pragma once
#include "tools.hpp"

namespace loom_ai::bridge {
using Cancelled = std::function<bool()>;
using Decision = std::function<void(bool)>;
using Review = std::function<void(const QString&, const QString&, Cancelled, Decision)>;

/** @brief 显示将发送给模型的精确投影，默认拒绝。 */
void confirmSharing(const QString& capability, const QString& text, Cancelled, Decision);
/** @brief 真实工作区根实例是唯一申请、调用及撤回主体。 */
Task activate(pr::Context root, Review review);
/** @brief 目录与审批为必要依赖，受管任务另按需装入。 */
std::vector<pr::ServiceRequirement> requirements();
/** @brief 只向 AI 侧暴露可选工具端口。 */
std::vector<pr::ServiceOutput> outputs();
} // namespace loom_ai::bridge

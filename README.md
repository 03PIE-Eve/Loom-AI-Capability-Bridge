# Loom AI Capability Bridge

在 Loom「开始」页选择「调用平台能力」，让 Agent 使用当前工作区明确开放的业务操作。桥是可选原生插件。它只负责能力筛选、参数核验、平台审批、任务进度和结果分享。卸下桥后，普通文档和直接问答都可继续使用。

## 启用

1. 在 Loom 2.2.0 安装 LLM 1.6.0、UI 和 Session 0.14.0、Agent 0.26.0 和 Harness 0.18.0。使用支持工具调用的本机模型，配置会话历史和 Harness 动作目录。
2. 导入 [Platform 0.2.0](https://github.com/03PIE-Eve/Loom-Platform/releases/tag/v0.2.0) 的 Permission 和 Capability。受管任务另装 Task。再安装发布目标能力的业务插件。
3. 安装本仓 0.2.0 的 `loom_ai_capability_bridge.pluginpkg`，为工作区实例 `loom.ai.capability.bridge` 设置准入规则。默认不公开任何能力。目录声明、版本、效果、执行模式、权限列表及投影字段都要匹配才会显示预设。

以上原生包统一使用契约 9，更新后须重启工作台。仍使用 Loom 2.1.0 时请保留契约 8 的整套插件和桥 0.1.0。

下面是[联装测试](tests/installed)的两个示例。统计和导出由 [Platform 文档样例](https://github.com/03PIE-Eve/Loom-Platform/tree/main/tests/native)提供，正式桥包不含这些业务。测试导出前将目录改为本机已存在的专用目录。仅验证统计时可去掉第二项。

~~~json
{
  "capabilities": [
    {
      "id": "document.stats",
      "version": "1.0.0",
      "effect": "read",
      "execution": "direct",
      "permissions": ["document.read"],
      "outputs": ["words"]
    },
    {
      "id": "document.export",
      "version": "1.0.0",
      "effect": "write",
      "execution": "tracked",
      "permissions": ["file.write"],
      "outputs": [],
      "pathField": "path",
      "directory": "D:/LoomExports"
    }
  ]
}
~~~

每次运行只允许一个平台动作，不需要附件。先核对平台展示的调用者、权限和完整参数，再决定是否执行。导出只接受新文件名，审批显示最终路径。执行成功后另行确认发给模型的内容。导出只可分享完成事实。拒绝分享和迟到的停止均不会撤销已提交的文件。遇到「待核实」时请先检查实际业务结果，系统不会自动重放。

## 构建与验证

使用 Windows x64、匹配 [Workbench SDK 2.2.0](https://github.com/03PIE-Eve/Loom/releases/tag/sdk-v2.2.0) 的 MSVC、Qt 5.15.2、CMake 和 Ninja。将下列环境变量指向各自的安装前缀。

| 变量 | 内容 |
| --- | --- |
| `PLUGIN_RUNTIME_WORKBENCH_SDK` | Workbench SDK 2.2.0，契约 9，PluginRuntime 1.0.0 |
| `PLUGIN_RUNTIME_QT5152_ROOT` | Qt 5.15.2 MSVC x64 |
| `LOOM_AI_CONTRACTS` | [AI Contracts 3.2.0](https://github.com/03PIE-Eve/Loom-AI-Contracts/releases/tag/v3.2.0) |
| `LOOM_PLATFORM_CONTRACTS` | [Platform Contracts 1.2.0](https://github.com/03PIE-Eve/Loom-Platform-Contracts/releases/tag/v1.2.0) |

~~~powershell
cmake --preset msvc-release
cmake --build --preset msvc-release
ctest --preset msvc-release --no-tests=error
cmake --build --preset msvc-release --target loom_ai_capability_bridge_package
~~~

配置时校验 nlohmann/json 3.12.0 的固定 SHA-256。离线构建可传 `-DLOOM_JSON_HEADER=D:/deps/json.hpp` 指定相同的官方单头文件。协议测试覆盖字段精度、准入、分次确认、授权撤回和受管任务。

[联装入口](tests/installed/CMakeLists.txt)独立配置。将上表四个前缀放入 `CMAKE_PREFIX_PATH`，传入 `LLM_SOURCE`、`PLATFORM_SOURCE`、`LOOM_SOURCE` 三个仓库路径、同一 Loom 提交的 `LOOM_AI_TEST_MODULE_BUILD`、隔离的 `LOOM_AI_TEST_RUNTIME` 和 `LOOM_AI_TEST_PACKAGES`。目录应包含入口列出的五个 AI 基础与增强包、桥、五个 P1 包和五个文档测试包。使用 Python 3.9+。构建后运行 `ctest --test-dir <构建目录> --no-tests=error --output-on-failure`。默认使用合成回环回复。设置 `LOOM_AI_TEST_LIVE_VLLM` 和 `LOOM_AI_TEST_PORT` 可追加本机真实统计及导出测试。

[设计与撤销规则](docs/decision.md) · [Loom 组合验收](https://github.com/03PIE-Eve/Loom/blob/main/docs/ai-acceptance.md) · [第三方声明](NOTICE.txt)

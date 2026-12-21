# Loom AI Capability Bridge

在 Loom「开始」页选择「调用平台能力」，让 Agent 使用当前工作区明确开放的业务操作。桥是可选原生插件。它只负责能力筛选、参数核验、平台审批、任务进度和结果分享。卸下桥后，普通文档和直接问答都可继续使用。

## 启用

1. 在 Loom 2.2.8 安装 LLM 1.6.0、UI 0.14.3、Session 0.14.0、Agent 0.26.0 和 Harness 0.18.0。使用支持工具调用的本机模型，配置会话历史和 Harness 动作目录。
2. 导入 [Platform 0.2.0](https://github.com/03PIE-Eve/Loom-Platform/releases/tag/v0.2.0) 的 Permission 和 Capability。受管任务另装 Task。再安装发布目标能力的业务插件。
3. 安装本仓 0.2.0 的 `loom_ai_capability_bridge.pluginpkg`，为工作区实例 `loom.ai.capability.bridge` 设置准入规则。默认不公开任何能力。目录声明、版本、效果、执行模式、权限列表及投影字段都要匹配才会显示预设。

能力桥 0.2.0 及其配套使用契约 9。更换已加载的桥 DLL 需要重启工作台。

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

使用 Windows x64、匹配 [Workbench SDK 2.2.8](https://github.com/03PIE-Eve/Loom/releases/tag/sdk-v2.2.8) 的 MSVC、Qt 5.15.2、CMake 3.22 或更高版本和 Ninja。将下列环境变量指向各自的安装前缀。

| 变量 | 内容 |
| --- | --- |
| `PLUGIN_RUNTIME_WORKBENCH_SDK` | Workbench SDK 2.2.8，契约 9，PluginRuntime 1.0.0 |
| `PLUGIN_RUNTIME_QT5152_ROOT` | Qt 5.15.2 MSVC x64 |
| `LOOM_AI_CONTRACTS` | [AI Contracts 3.2.0](https://github.com/03PIE-Eve/Loom-AI-Contracts/tree/ce8a42339c207ce50dd71b094a4ee75a39239921) |
| `LOOM_PLATFORM_CONTRACTS` | [Platform Contracts 1.2.0](https://github.com/03PIE-Eve/Loom-Platform-Contracts/releases/tag/v1.2.0) |

~~~powershell
cmake --preset msvc-release
cmake --build --preset msvc-release
ctest --preset msvc-release --no-tests=error
cmake --build --preset msvc-release --target loom_ai_capability_bridge_package
~~~

配置时校验 nlohmann/json 3.12.0 的固定 SHA-256。离线构建可传 `-DLOOM_JSON_HEADER=D:/deps/json.hpp` 指定相同的官方单头文件。协议测试覆盖字段精度、准入、分次确认、授权撤回和受管任务。

## 在 Loom 2.2.8 上联装

使用 [LLM 安装宿主](https://github.com/03PIE-Eve/Loom-AI-LLM/tree/a55e2ed077e56eb75012886e2fa728efcae9438e/tests/integration/start)和 [Platform 样例](https://github.com/03PIE-Eve/Loom-Platform/tree/3728b4633ae41d1e21f6a61602fc2e0c7f332866/tests/native)。按 LLM 的「固定 2.2.8 联装输入」安装正式 SDK 和契约，准备干净的 Loom 发行检出、Python 3.9+、PowerShell 7.2+ 与新的 `$work`。在 LLM 仓执行准备步骤时，在 `installed_inputs.py` 命令末尾追加 `--additional "$bridge/tests/installed/platform-packages.json"`。保留同源私有库、三角色副本和输入回执。不要在 A 线目录上增删包。

回到桥仓根目录运行下列命令。`$llm` 和 `$platform` 分别是上方两个检出的根目录。`$loom` 是构建测试宿主使用的工作台检出。

~~~powershell
./tests/installed/verify.ps1 -Work $work -Loom $loom -Platform $platform -LLM $llm
~~~

默认执行 15 项受控回环测试。[Windows 工作流](.github/workflows/installed-offline.yml)固定五个依赖仓，按同一入口运行。要加入本机真实统计、导出续写和撤下桥后的直接问答，在准备好的新目录首次运行时追加 `-Model qwen35-4b -Port 8000`，共 18 项。仅许可合成文档和本机回环端口。用量终帧和历史库按运行号对账，挂卸测试再次核对原生导出。查看 `inputs.json`、`samples.txt`、`registered.txt` 和 `installed.xml`。

目录备有三角色、九个 AI 包和五个正式平台服务，脚本只编译五个文档样例。统计工作区不安装 Task 和附件插件，导出场景另装 Task 和观测，菜单及脚本再装 Storage。桥、Agent 和 Harness 都从正式包安装。

## 六个需重启包的逐包验证

使用相同的宿主与正式输入。另建一个独立的目录，放入 UI、Capability Bridge、Harness、Session、LLM、Agent 各自从契约 9 源码生成的递增测试包，文件名与正式包相同。例如将 LLM 仓的 [next_patch.cmake](https://github.com/03PIE-Eve/Loom-AI-LLM/blob/a55e2ed077e56eb75012886e2fa728efcae9438e/tests/integration/start/next_patch.cmake) 绝对路径传给每个仓独立构建的 `-DCMAKE_PROJECT_INCLUDE`，指定 `msvc-release` 预设与新的 `-B` 目录，构建对应的 `loom_ai_*_package` 目标。不得上传这些隔离包或覆盖原始输入。

执行上方脚本时追加 `-RestartPackages <递增包目录>`。组合为 15 项受控回环和 6 项逐包重启。另指定真实模型时共 24 项。每个新场景使用单独的临时工作区。先让六个插件和权限、能力服务实际启用，再审阅一个包，核对配套复用、旧审阅拒绝、已安装摘要与当前运行代次。另一个进程重开后只允许目标包切换到新版本，六个包均须只有一个实例且无待重启标识。这一组不发送模型请求。

[设计与撤销规则](docs/decision.md) · [Loom 组合验收](https://github.com/03PIE-Eve/Loom/blob/main/docs/ai-acceptance.md) · [第三方声明](NOTICE.txt)

/** @file main.cpp
 * @brief 启动真实隔离工作台。本程序只接受 Python 验收入口创建的临时配置。
 */
#include "scenario_base.hpp"
#include "restart.hpp"
#include <QLibrary>
#include <QStandardPaths>
#include <iostream>

int main(int argc, char** argv)
{
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setOrganizationName("LoomAiIntegration");
    try {
        const auto args = app.arguments();
        const bool upgrade = args.value(3) == "stage-update" || args.value(3) == "verify-restart";
        verify(args.size() == 7 && (upgrade || args[5].toUShort()), "unexpected installation arguments");
        const QFileInfo profile(args[6]);
        verify(profile.isDir() && !profile.isSymLink() && profile.fileName().startsWith("loom-platform-") &&
               profile.canonicalPath() == QDir(QDir::tempPath()).canonicalPath() &&
               QDir(args[6]).exists(".isolated"), "invalid temporary workspace");
        QCoreApplication::setApplicationName("LoomStart-" + profile.fileName());
        QLibrary ui(QDir(args[1]).absoluteFilePath("plugin_runtime_ui.dll"));
        ui.setLoadHints(QLibrary::PreventUnloadHint);
        if (!ui.load()) throw std::runtime_error(ui.errorString().toStdString());
        std::cout << std::unitbuf << "case=" << args[3].toStdString() << " pid=" << app.applicationPid() << '\n';
        InstalledHost host(args[1], args[6]);
        if (upgrade)
            acceptance::checkRestart(host, QDir(args[2]), QDir(args[5]), args[4], args[3] == "verify-restart");
        else
            acceptance::Scenario(host, QDir(args[2]), QDir(args[6]), args[3], args[4], args[5].toUShort()).run();
        host.close();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "platform installation: " << error.what() << '\n';
        return 1;
    }
}

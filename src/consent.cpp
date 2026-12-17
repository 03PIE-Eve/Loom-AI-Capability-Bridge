/** @file consent.cpp
 * @brief 执行成功后仅展示获准字段。关闭、取消或插件退役均不发送结果。
 */
#include "bridge.hpp"
#include <QDialog>
#include <QDialogButtonBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

namespace loom_ai::bridge {
void confirmSharing(const QString& capability, const QString& text, Cancelled cancelled, Decision decide)
{
    auto dialog = std::make_unique<QDialog>();
    dialog->setObjectName("LoomPlatformShare");
    dialog->setWindowTitle(QObject::tr("将 %1 的以下结果发送给模型？").arg(capability));
    dialog->setAttribute(Qt::WA_QuitOnClose, false);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    auto* layout = new QVBoxLayout(dialog.get());
    auto* preview = new QPlainTextEdit(text, dialog.get());
    preview->setReadOnly(true);
    layout->addWidget(preview);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Yes | QDialogButtonBox::Cancel, dialog.get());
    buttons->button(QDialogButtonBox::Yes)->setText(QObject::tr("仅发送一次"));
    buttons->button(QDialogButtonBox::Yes)->setAutoDefault(false);
    buttons->button(QDialogButtonBox::Cancel)->setText(QObject::tr("不发送"));
    buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, dialog.get(), &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog.get(), &QDialog::reject);
    auto* watch = new QTimer(dialog.get());
    QObject::connect(watch, &QTimer::timeout, dialog.get(), [box = dialog.get(), cancelled] {
        if (cancelled()) box->reject();
    });
    watch->start(100);
    auto approved = std::make_shared<bool>(false);
    QObject::connect(dialog.get(), &QDialog::accepted, [approved] { *approved = true; });
    QObject::connect(dialog.get(), &QObject::destroyed, [approved, decide = std::move(decide)] { decide(*approved); });
    dialog.release()->open();
}
} // namespace loom_ai::bridge

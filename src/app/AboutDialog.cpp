#include "app/AboutDialog.h"

#include "app/Theme.h"

#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSaveFile>
#include <QUrl>
#include <QVBoxLayout>

namespace pagiseal::app {

AboutDialog::AboutDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle(tr("PagiSeal について"));
    auto* outer = new QVBoxLayout(this);
    outer->setSizeConstraint(QLayout::SetMinAndMaxSize); // 文字を大きくしても、折り返した文が切れないようにする
    outer->setContentsMargins(16, 16, 16, 18);
    outer->setSpacing(theme::kPadding);

    // アイコンと、大きな名前・版
    auto* card = new QFrame;
    card->setObjectName("aboutCard");
    card->setMinimumWidth(theme::kAboutWidth);
    auto* cardLayout = new QHBoxLayout(card);
    cardLayout->setContentsMargins(26, 24, 26, 24);
    cardLayout->setSpacing(32);
    auto* picture = new QLabel;
    const QSize size(theme::kAboutIcon, theme::kAboutIcon);
    picture->setFixedSize(size);
    picture->setPixmap(QIcon(":/app/pagiseal.svg").pixmap(size, devicePixelRatioF()));
    cardLayout->addWidget(picture);
    auto* details = new QVBoxLayout;
    details->setSpacing(theme::kPadding);
    details->addStretch();
    auto* name = new QLabel(QStringLiteral("PagiSeal"));
    name->setObjectName("aboutName");
    details->addWidget(name);
    auto* version = new QLabel(tr("バージョン %1").arg(QApplication::applicationVersion()));
    version->setTextInteractionFlags(Qt::TextSelectableByMouse);
    details->addWidget(version);
    details->addWidget(new QLabel(tr("PDF の閲覧・編集アプリ")));
    details->addStretch();
    cardLayout->addLayout(details, 1);
    outer->addWidget(card, 1);

    auto* links = new QHBoxLayout;
    links->setSpacing(16);
    links->addStretch();
    const auto addLink = [&](const QString& text, const QString& hint, auto action) {
        auto* button = new QPushButton(text);
        button->setToolTip(hint);
        button->setAutoDefault(false);
        connect(button, &QPushButton::clicked, this, action);
        links->addWidget(button);
    };
    if (const QString page = QStringLiteral(PAGISEAL_HOMEPAGE); !page.isEmpty())
        addLink(tr("Web サイト"), page, [this, page] { openUrl(QUrl(page), page); });
    addLink(tr("ライセンス"), tr("GNU Affero General Public License version 3"),
            [this] { openUrl(QUrl::fromLocalFile(documentPath(":/licenses/LICENSE", "LICENSE.txt")), "LICENSE.txt"); });
    addLink(tr("使っている部品"), tr("PagiSeal が使っているソフトウェアと、そのライセンス"), [this] {
        openUrl(QUrl::fromLocalFile(documentPath(":/licenses/THIRD_PARTY.md", "THIRD-PARTY-NOTICES.txt")), "THIRD-PARTY-NOTICES.txt");
    });
    links->addStretch();
    outer->addSpacing(4);
    outer->addLayout(links);
    outer->addSpacing(4);

    const auto addLine = [&](const QString& text, const char* style = "") {
        auto* line = new QLabel(text);
        line->setObjectName(style);
        line->setAlignment(Qt::AlignCenter);
        line->setWordWrap(true);
        outer->addWidget(line);
        return line;
    };
    addLine(QStringLiteral("PagiSeal © 2026 TOSHIYA INOUE"));
    QLabel* contact = addLine(tr("お問い合わせ：%1").arg(QStringLiteral("<a href=\"mailto:%1\" style=\"color:%2\">%1</a>")
                                                  .arg("apps@fhs.fukuoka.jp", theme::colors().accent.name())));
    contact->setTextInteractionFlags(Qt::TextBrowserInteraction);
    contact->setOpenExternalLinks(true);
    addLine(theme::note(tr("無料で使えるオープンソースのソフトウェアです（AGPL-3.0-or-later）。"
                           "MuPDF（AGPLv3）、Qt（LGPLv3、© The Qt Company Ltd.）、Tesseract・OpenSSL（Apache-2.0）、Leptonica（BSD-2-Clause）、ONNX Runtime（MIT）、PP-OCR（Apache-2.0）、国立国会図書館の NDLOCR-Lite（CC BY 4.0）、"
                           "HarfBuzz（MIT）、BIZ UDゴシック・BIZ UD明朝（OFL-1.1）を使っています。")),
            "quiet");
    m_status = addLine({}, "aboutError");
    m_status->hide();
}

QString AboutDialog::documentPath(const QString& resource, const QString& fileName)
{
    const QString installed = QDir(QApplication::applicationDirPath()).filePath("licenses/" + fileName);
    if (QFileInfo::exists(installed))
        return installed;
    const QString folder = QDir::temp().filePath("PagiSeal");
    QFile in(resource);
    QSaveFile out(QDir(folder).filePath(fileName));
    if (!QDir().mkpath(folder) || !in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly))
        return {};
    out.write(in.readAll());
    return out.commit() ? out.fileName() : QString();
}

void AboutDialog::openUrl(const QUrl& url, const QString& name)
{
    const bool ok = !url.isEmpty() && QDesktopServices::openUrl(url);
    m_status->setText(tr("開けませんでした：%1").arg(name));
    m_status->setVisible(!ok);
}

} // namespace pagiseal::app

#include "app/Reader.h"

#include "app/DocumentTab.h"
#include "app/PageView.h"

#include <QLocale>
#include <QTextToSpeech>

namespace pagiseal::app {

QStringList sentencesOf(const QString& text)
{
    QStringList result;
    QString now;
    const auto flush = [&] {
        if (const QString s = now.simplified(); !s.isEmpty())
            result << s;
        now.clear();
    };
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar ch = text[i];
        if (ch == u'\n' || ch == u'\r') {
            // 空の行は文の切れ目。ほかは紙面の折り返しなので、英文だけ空白を入れてつなぐ
            if (i + 1 < text.size() && text[i + 1] == u'\n')
                flush();
            else if (!now.isEmpty() && now.back().unicode() < 0x3000)
                now += u' ';
            continue;
        }
        now += ch;
        const bool end = QStringLiteral("。！？!?").contains(ch) || (ch == u'.' && i + 1 < text.size() && text[i + 1].isSpace());
        if (end || now.size() > 300)
            flush();
    }
    flush();
    return result;
}

Reader::Reader(QObject* parent) : QObject(parent) {}

QString Reader::start(DocumentTab* tab, const QString& wanted)
{
    stop();
    const QStringList engines = QTextToSpeech::availableEngines();
    QString engine = wanted;
    for (const QString& name : engines)
        if (engine.isEmpty() && name != "mock") // mock は、音の出ない検査用
            engine = name;
    if (engine.isEmpty())
        return tr("この環境には、読み上げの音声がありません。\nWindows 版では、Windows の音声で読み上げます。");
    if (!m_speech || m_engine != engine) {
        delete m_speech;
        m_speech = new QTextToSpeech(engine, this);
        m_engine = engine;
        connect(m_speech, &QTextToSpeech::stateChanged, this, [this](QTextToSpeech::State state) {
            if (state == QTextToSpeech::Ready && m_tab)
                QMetaObject::invokeMethod(this, &Reader::next, Qt::QueuedConnection);
            else if (state == QTextToSpeech::Error)
                stop();
        });
    }
    if (m_speech->state() == QTextToSpeech::Error)
        return tr("読み上げの音声を使えません：%1").arg(m_speech->errorString());
    bool complete = false;
    const QString selected = tab->view()->selectedText(&complete);
    m_waiting = sentencesOf(selected);
    m_page = m_waiting.isEmpty() ? tab->view()->currentPage() : -1;
    m_tab = tab;
    if (m_speech->availableLocales().contains(QLocale(QLocale::Japanese, QLocale::Japan)))
        m_speech->setLocale(QLocale(QLocale::Japanese, QLocale::Japan));
    emit changed();
    next();
    return {};
}

void Reader::next()
{
    if (!m_tab) {
        stop();
        return;
    }
    if (m_speech->state() == QTextToSpeech::Speaking || m_speech->state() == QTextToSpeech::Synthesizing)
        return;
    while (m_waiting.isEmpty() && m_page >= 0 && m_page < m_tab->view()->pageCount()) {
        std::string text;
        if (!m_tab->perform([&, page = m_page](pdf::Document& d) { text = d.pageText(page); }).isEmpty())
            break;
        m_waiting = sentencesOf(QString::fromStdString(text));
        if (!m_waiting.isEmpty() && m_tab->view()->currentPage() != m_page)
            m_tab->view()->goToPage(m_page);
        ++m_page;
    }
    if (m_waiting.isEmpty()) {
        stop();
        return;
    }
    m_speech->say(m_waiting.takeFirst());
}

void Reader::stop()
{
    const bool was = m_tab != nullptr;
    m_tab = nullptr;
    m_waiting.clear();
    m_page = -1;
    if (m_speech)
        m_speech->stop();
    if (was)
        emit changed();
}

} // namespace pagiseal::app

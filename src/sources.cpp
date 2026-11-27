#include "sources.h"

#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>
#include <QXmlStreamReader>

namespace {

const int kMaxArticles = 4;

bool https(const QString &url) {
    const QUrl parsed(url);
    return parsed.scheme() == QLatin1String("https") && !parsed.host().isEmpty();
}

bool lettersOnly(const QString &symbol) {
    if (symbol.size() < 1 || symbol.size() > 5)
        return false;
    for (const QChar mark : symbol) {
        if (!mark.isLetter())
            return false;
    }
    return true;
}

// A display string is a number only when every character is one. The value
// is not read. A word in that column is not shown.
bool plainNumber(QString text) {
    text = text.simplified();
    text.remove(QLatin1Char('$'));
    text.remove(QLatin1Char(','));
    text.remove(QLatin1Char(' '));
    if (text.startsWith(QLatin1Char('+')) || text.startsWith(QLatin1Char('-')))
        text.remove(0, 1);
    if (text.isEmpty() || text == QLatin1String("."))
        return false;
    bool dot = false;
    for (const QChar mark : text) {
        if (mark == QLatin1Char('.')) {
            if (dot)
                return false;
            dot = true;
            continue;
        }
        if (!mark.isDigit())
            return false;
    }
    return true;
}

bool percentNumber(QString text) {
    text = text.simplified();
    if (!text.endsWith(QLatin1Char('%')))
        return false;
    text.chop(1);
    return plainNumber(text);
}

} // namespace

QVector<Article> parseFeed(const QByteArray &xml) {
    QVector<Article> articles;
    QXmlStreamReader reader(xml);
    QString title;
    QString url;
    bool inItem = false;
    while (!reader.atEnd() && articles.size() < kMaxArticles) {
        reader.readNext();
        const auto name = reader.name();
        if (reader.isStartElement() && (name == QLatin1String("item") || name == QLatin1String("entry"))) {
            inItem = true;
            title.clear();
            url.clear();
            continue;
        }
        if (!inItem)
            continue;
        if (reader.isStartElement() && name == QLatin1String("title")) {
            title = reader.readElementText(QXmlStreamReader::SkipChildElements).simplified();
            if (title.size() > 180)
                title = title.left(180).simplified();
            continue;
        }
        if (reader.isStartElement() && name == QLatin1String("link")) {
            const QString href = reader.attributes().value(QLatin1String("href")).toString().trimmed();
            if (url.isEmpty() && https(href))
                url = href;
            const QString text = reader.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
            if (url.isEmpty() && https(text))
                url = text;
            continue;
        }
        if (reader.isEndElement() && (name == QLatin1String("item") || name == QLatin1String("entry"))) {
            inItem = false;
            if (title.isEmpty() || !https(url))
                continue;
            bool duplicate = false;
            for (const Article &have : articles)
                duplicate = duplicate || have.url == url;
            if (!duplicate)
                articles.append({title, url});
        }
    }
    return articles;
}

NasdaqBoard parseNasdaqDollarVolume(const QByteArray &json) {
    const QJsonObject block = QJsonDocument::fromJson(json)
                                  .object()
                                  .value(QLatin1String("data"))
                                  .toObject()
                                  .value(QLatin1String("STOCKS"))
                                  .toObject()
                                  .value(QLatin1String("MostActiveByDollarVolume"))
                                  .toObject();
    const QJsonObject table = block.value(QLatin1String("table")).toObject();
    const QJsonObject headers = table.value(QLatin1String("headers")).toObject();
    // The share-volume table uses the same key for a different column.
    if (headers.value(QLatin1String("lastSalePrice")).toString() != QLatin1String("Last"))
        return {};
    if (headers.value(QLatin1String("change")).toString() != QLatin1String("% Change"))
        return {};
    NasdaqBoard board;
    const QJsonArray rows = table.value(QLatin1String("rows")).toArray();
    for (const QJsonValue &value : rows) {
        if (board.rows.size() >= kMaxArticles)
            break;
        const QJsonObject row = value.toObject();
        const QString symbol = row.value(QLatin1String("symbol")).toString().trimmed();
        if (!lettersOnly(symbol))
            continue;
        const QString last = row.value(QLatin1String("lastSalePrice")).toString().simplified();
        const QString net = row.value(QLatin1String("lastSaleChange")).toString().simplified();
        const QString pct = row.value(QLatin1String("change")).toString().simplified();
        if (!plainNumber(last) || !plainNumber(net) || !percentNumber(pct))
            continue;
        Article article;
        article.title = (symbol + QStringLiteral("  ") + last + QStringLiteral("  ") + net + QStringLiteral("  ") + pct).simplified();
        if (article.title.size() > 180)
            article.title = article.title.left(180).simplified();
        article.url = QStringLiteral("https://www.nasdaq.com/market-activity/stocks/") + symbol.toLower();
        bool duplicate = false;
        for (const Article &have : board.rows)
            duplicate = duplicate || have.url == article.url;
        if (!duplicate)
            board.rows.append(article);
    }
    if (board.rows.isEmpty())
        return {};
    board.asOf = block.value(QLatin1String("dataAsOf")).toString().simplified();
    return board;
}

void SourceFetcher::fetch() {
    if (m_abort)
        return;
    // Nasdaq publishes this ranking. CME's site does not answer from here,
    // and a post is not a quote, so those classes are left empty.
    const QUrl url(QStringLiteral(
        "https://api.nasdaq.com/api/marketmovers?assetclass=stocks&exchangetype=nasdaq"));
    QNetworkAccessManager network;
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Keystone/1.0"));
    request.setRawHeader("Accept", "application/json");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply *reply = network.get(request);
    QEventLoop loop;
    m_loop = &loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(8000);
    loop.exec();
    m_loop = nullptr;
    if (m_abort) {
        reply->abort();
        reply->deleteLater();
        return;
    }
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray body = reply->readAll();
    if (!timer.isActive())
        reply->abort();
    reply->deleteLater();
    if (status < 200 || status >= 300 || body.size() > 500000) {
        emit ready(QByteArray(), false);
        return;
    }
    const NasdaqBoard board = parseNasdaqDollarVolume(body);
    if (board.rows.isEmpty()) {
        emit ready(QByteArray(), false);
        return;
    }
    QJsonArray stock;
    for (const Article &article : board.rows) {
        stock.append(QJsonObject{
            {QStringLiteral("title"), article.title},
            {QStringLiteral("url"), article.url},
        });
    }
    QJsonObject object{{QStringLiteral("Stock"), stock}};
    if (!board.asOf.isEmpty()) {
        object.insert(QStringLiteral("asOf"), QJsonObject{{QStringLiteral("Stock"), board.asOf}});
    }
    emit ready(QJsonDocument(object).toJson(QJsonDocument::Compact), true);
}

void SourceFetcher::abort() {
    m_abort = true;
    if (m_loop)
        m_loop->quit();
}

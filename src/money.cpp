#include "money.h"

#include <QEventLoop>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPair>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QXmlStreamReader>
#include <zlib.h>

#include <limits>

namespace {

struct RawSeries {
    QVector<QPair<QString, double>> points;
};

const QStringList kPockets = {
    QStringLiteral("MCU.M"),
    QStringLiteral("MDD.M"),
    QStringLiteral("MDL.M"),
    QStringLiteral("MDTS.M"),
    QStringLiteral("MMFGB.M"),
};

bool wanted(const QString &name) {
    return name == QLatin1String("M2.M") || kPockets.contains(name);
}

QByteArray inflateRaw(const uchar *in, int inSize, int outSize, bool *ok) {
    *ok = false;
    if (inSize <= 0 || outSize <= 0 || outSize > 40000000)
        return {};
    QByteArray out(outSize, Qt::Uninitialized);
    z_stream stream{};
    stream.next_in = const_cast<Bytef *>(in);
    stream.avail_in = static_cast<uInt>(inSize);
    stream.next_out = reinterpret_cast<Bytef *>(out.data());
    stream.avail_out = static_cast<uInt>(outSize);
    if (inflateInit2(&stream, -MAX_WBITS) != Z_OK)
        return {};
    const int rc = inflate(&stream, Z_FINISH);
    inflateEnd(&stream);
    if (rc != Z_STREAM_END || static_cast<int>(stream.total_out) != outSize)
        return {};
    *ok = true;
    return out;
}

double atBack(const QVector<QPair<QString, double>> &points, int fromEnd, bool *ok) {
    const int index = points.size() - 1 - fromEnd;
    if (index < 0) {
        *ok = false;
        return 0;
    }
    *ok = true;
    return points.at(index).second;
}

} // namespace

MoneyRead parseH6(const QByteArray &xml) {
    MoneyRead read;
    QHash<QString, RawSeries> series;
    QXmlStreamReader reader(xml);
    QString current;
    bool keep = false;
    RawSeries building;
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement() && reader.name() == QLatin1String("Series")) {
            const QString name = reader.attributes().value(QLatin1String("SERIES_NAME")).toString();
            const bool monthly = reader.attributes().value(QLatin1String("FREQ")) == QLatin1String("129");
            const bool adjusted = reader.attributes().value(QLatin1String("ADJUSTED")) == QLatin1String("SA");
            keep = monthly && adjusted && wanted(name);
            current = keep ? name : QString();
            building = {};
            continue;
        }
        if (!keep)
            continue;
        if (reader.isStartElement() && reader.name() == QLatin1String("Obs")) {
            bool numeric = false;
            const double value = reader.attributes().value(QLatin1String("OBS_VALUE")).toDouble(&numeric);
            const QString period = reader.attributes().value(QLatin1String("TIME_PERIOD")).toString();
            if (numeric && period.size() >= 10)
                building.points.append({period, value});
            continue;
        }
        if (reader.isEndElement() && reader.name() == QLatin1String("Series")) {
            RawSeries &have = series[current];
            if (building.points.size() > have.points.size())
                have = building;
            keep = false;
            current.clear();
        }
    }
    if (reader.hasError() && series.isEmpty())
        return read;
    const RawSeries m2 = series.value(QStringLiteral("M2.M"));
    if (m2.points.size() < 2)
        return read;
    bool ok = false;
    read.level = atBack(m2.points, 0, &ok);
    read.asOf = m2.points.last().first;
    read.month = read.level - atBack(m2.points, 1, &ok);
    read.yearKnown = m2.points.size() >= 13;
    if (read.yearKnown)
        read.year = read.level - atBack(m2.points, 12, &ok);
    for (const QString &id : kPockets) {
        const RawSeries pocket = series.value(id);
        if (pocket.points.size() < 2)
            continue;
        MoneyPart part;
        part.id = id;
        part.billions = atBack(pocket.points, 0, &ok);
        part.month = part.billions - atBack(pocket.points, 1, &ok);
        part.yearKnown = pocket.points.size() >= 13;
        if (part.yearKnown)
            part.year = part.billions - atBack(pocket.points, 12, &ok);
        read.parts.append(part);
    }
    read.ok = !read.parts.isEmpty();
    return read;
}

QByteArray unzipH6(const QByteArray &zip, bool *ok) {
    *ok = false;
    int offset = 0;
    const int size = zip.size();
    while (offset + 30 <= size) {
        if (zip.at(offset) != 'P' || zip.at(offset + 1) != 'K' || zip.at(offset + 2) != 3 || zip.at(offset + 3) != 4)
            break;
        const uchar *p = reinterpret_cast<const uchar *>(zip.constData() + offset);
        const int method = p[8] | (p[9] << 8);
        const int flags = p[6] | (p[7] << 8);
        const qint64 compressed = qint64(p[18]) | (qint64(p[19]) << 8) | (qint64(p[20]) << 16) | (qint64(p[21]) << 24);
        const qint64 uncompressed = qint64(p[22]) | (qint64(p[23]) << 8) | (qint64(p[24]) << 16) | (qint64(p[25]) << 24);
        const int nameLength = p[26] | (p[27] << 8);
        const int extraLength = p[28] | (p[29] << 8);
        const qint64 dataAt = qint64(offset) + 30 + nameLength + extraLength;
        if (extraLength < 0 || dataAt > size)
            return {};
        const QByteArray name = zip.mid(offset + 30, nameLength);
        // Bit 3 stores the sizes after the payload. This reader does not walk that.
        if (flags & 0x8)
            return {};
        if (compressed < 0 || dataAt + compressed > size)
            return {};
        if (name == QByteArrayLiteral("H6_data.xml")) {
            if (compressed > 40000000 || uncompressed > 40000000)
                return {};
            if (method == 0) {
                if (uncompressed != compressed)
                    return {};
                *ok = true;
                return zip.mid(int(dataAt), int(uncompressed));
            }
            if (method != 8)
                return {};
            return inflateRaw(reinterpret_cast<const uchar *>(zip.constData() + dataAt), int(compressed), int(uncompressed), ok);
        }
        offset = int(dataAt + compressed);
    }
    return {};
}

void MoneyFetcher::fetch() {
    if (m_abort)
        return;
    QNetworkAccessManager network;
    QNetworkRequest request(QUrl(QStringLiteral("https://www.federalreserve.gov/releases/h6/data/FRB_h6_xml.zip")));
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Keystone/1.0"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply *reply = network.get(request);
    QEventLoop loop;
    m_loop = &loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(30000);
    loop.exec();
    m_loop = nullptr;
    if (m_abort) {
        reply->abort();
        reply->deleteLater();
        return;
    }
    const bool timedOut = !timer.isActive();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray zip = reply->readAll();
    if (timedOut)
        reply->abort();
    reply->deleteLater();
    if (timedOut || status < 200 || status >= 300 || zip.size() < 30 || zip.size() > 6000000) {
        emit ready(QByteArray(), false);
        return;
    }
    bool unzipped = false;
    const QByteArray xml = unzipH6(zip, &unzipped);
    const MoneyRead read = unzipped ? parseH6(xml) : MoneyRead{};
    if (!read.ok) {
        emit ready(QByteArray(), false);
        return;
    }
    QJsonArray parts;
    for (const MoneyPart &part : read.parts) {
        parts.append(QJsonObject{
            {"id", part.id},
            {"billions", part.billions},
            {"month", part.month},
            {"year", part.year},
            {"yearKnown", part.yearKnown},
        });
    }
    const QJsonObject object{
        {"asOf", read.asOf},
        {"level", read.level},
        {"month", read.month},
        {"year", read.year},
        {"yearKnown", read.yearKnown},
        {"parts", parts},
    };
    emit ready(QJsonDocument(object).toJson(QJsonDocument::Compact), true);
}

void MoneyFetcher::abort() {
    m_abort = true;
    if (m_loop)
        m_loop->quit();
}

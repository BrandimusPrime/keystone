#include "desk.h"

#include <QFile>
#include <QTimeZone>
#include <QUrl>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDir>
#include <algorithm>
#include <cmath>

Desk defaultDesk() {
    return {};
}

static double numberOr(const QJsonObject &object, const char *key, double fallback) {
    const QJsonValue value = object.value(QLatin1String(key));
    return value.isDouble() ? value.toDouble() : fallback;
}

Desk readDesk(const QString &path, QString *error) {
    Desk desk;
    if (path.isEmpty())
        return desk;
    QFile file(path);
    if (!file.exists())
        return desk;
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = file.errorString();
        return desk;
    }
    QJsonParseError parse;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject()) {
        if (error)
            *error = QString("bad desk");
        return desk;
    }
    const QJsonObject object = document.object();
    if (object.contains("cron"))
        desk.cron = object.value("cron").toString(desk.cron);
    if (object.contains("schema"))
        desk.schema = object.value("schema").toString(desk.schema);
    desk.notional = numberOr(object, "notional", desk.notional);
    desk.riskFraction = numberOr(object, "riskFraction", desk.riskFraction);
    desk.entryZ = numberOr(object, "entryZ", desk.entryZ);
    if (object.contains("horizonBars"))
        desk.horizonBars = qMax(8, object.value("horizonBars").toInt(desk.horizonBars));
    if (object.contains("holdBars"))
        desk.holdBars = qMax(1, object.value("holdBars").toInt(desk.holdBars));
    if (object.contains("chunk"))
        desk.chunk = qBound(1, object.value("chunk").toInt(desk.chunk), 500);
    if (object.contains("seriesCap"))
        desk.seriesCap = qMax(1, object.value("seriesCap").toInt(desk.seriesCap));
    for (const QJsonValue &market : object.value("markets").toArray()) {
        const QString name = market.toString();
        if (!name.isEmpty())
            desk.markets.append(name);
    }
    return desk;
}

int schemaSeconds(const QString &schema) {
    if (schema.endsWith("-1s"))
        return 1;
    if (schema.endsWith("-1h"))
        return 3600;
    if (schema.endsWith("-1d"))
        return 86400;
    return 60;
}

struct Listing {
    const char *venue;
    const char *access;
    const char *chip;
};

static Listing listingFor(const QString &market) {
    if (market == QLatin1String("GLBX.MDP3"))
        return {"CME Globex", "Futures account", "CME"};
    if (market == QLatin1String("XNAS.ITCH"))
        return {"Nasdaq", "Stock account", "Nasdaq"};
    if (market == QLatin1String("XBOS.ITCH"))
        return {"Nasdaq BX", "Stock account", "BX"};
    if (market == QLatin1String("EQUS.MINI"))
        return {"US equities", "Stock account", "EQUS"};
    if (market == QLatin1String("DBEQ.BASIC"))
        return {"US equities", "Stock account", "DBEQ"};
    if (market == QLatin1String("OPRA.PILLAR"))
        return {"US options", "Options account", "Options"};
    if (market.startsWith(QLatin1String("IFEU")) || market.startsWith(QLatin1String("IFUS"))
        || market.startsWith(QLatin1String("IFLL")) || market.startsWith(QLatin1String("NDEX")))
        return {"ICE", "Futures account", "ICE"};
    if (market.startsWith(QLatin1String("XEUR")))
        return {"Eurex", "Futures account", "Eurex"};
    return {nullptr, "Listing exchange", nullptr};
}

QString venueFor(const QString &market) {
    const Listing listing = listingFor(market);
    return listing.venue ? QString::fromUtf8(listing.venue) : market;
}

QString accessFor(const QString &market) {
    return QString::fromUtf8(listingFor(market).access);
}

QString chipFor(const QString &market) {
    const Listing listing = listingFor(market);
    return listing.chip ? QString::fromUtf8(listing.chip) : market;
}

static QString contractRoot(const QString &pair, const QString &symbol) {
    if (pair.endsWith(QLatin1String(".FUT")))
        return pair.left(pair.size() - 4);
    return symbol;
}

static bool forexRoot(const QString &key) {
    return key == QLatin1String("6E") || key == QLatin1String("6J") || key == QLatin1String("6B")
        || key == QLatin1String("6A") || key == QLatin1String("6C") || key == QLatin1String("6S")
        || key == QLatin1String("6N") || key == QLatin1String("6M");
}

QString productFor(const QString &pair, const QString &symbol) {
    const QString key = contractRoot(pair, symbol);
    if (key == QLatin1String("ES"))
        return QStringLiteral("E-mini S&P 500");
    if (key == QLatin1String("NQ"))
        return QStringLiteral("E-mini Nasdaq-100");
    if (key == QLatin1String("CL"))
        return QStringLiteral("WTI crude");
    if (key == QLatin1String("GC"))
        return QStringLiteral("Gold");
    if (key == QLatin1String("6E"))
        return QStringLiteral("EUR/USD futures");
    if (key == QLatin1String("6J"))
        return QStringLiteral("JPY/USD futures");
    if (key == QLatin1String("6B"))
        return QStringLiteral("GBP/USD futures");
    if (key == QLatin1String("6A"))
        return QStringLiteral("AUD/USD futures");
    if (key == QLatin1String("6C"))
        return QStringLiteral("CAD/USD futures");
    if (key == QLatin1String("6S"))
        return QStringLiteral("CHF/USD futures");
    if (key == QLatin1String("6N"))
        return QStringLiteral("NZD/USD futures");
    if (key == QLatin1String("6M"))
        return QStringLiteral("MXN/USD futures");
    if (key == QLatin1String("QQQ"))
        return QStringLiteral("Nasdaq-100 ETF");
    if (key == QLatin1String("SPY"))
        return QStringLiteral("S&P 500 ETF");
    if (key == QLatin1String("AAPL"))
        return QStringLiteral("Apple");
    if (key == QLatin1String("MSFT"))
        return QStringLiteral("Microsoft");
    if (!pair.isEmpty() && pair != symbol)
        return pair;
    return symbol;
}

QString assetFor(const QString &pair, const QString &symbol) {
    if (forexRoot(contractRoot(pair, symbol)))
        return QStringLiteral("Forex");
    if (pair.endsWith(QLatin1String(".FUT")))
        return QStringLiteral("Future");
    return QStringLiteral("Stock");
}

QString sourceUrlFor(const QString &asset, const QString &pair, const QString &symbol, const QString &page) {
    const QUrl given(page);
    if (given.scheme() == QLatin1String("https") && given.host() == QLatin1String("dexscreener.com")
        && given.path().size() > 1)
        return page;
    const QString root = contractRoot(pair, symbol);
    if (root == QLatin1String("ES"))
        return QStringLiteral("https://www.cmegroup.com/markets/equities/us-index/e-mini-sandp500.quotes.html");
    if (root == QLatin1String("NQ"))
        return QStringLiteral("https://www.cmegroup.com/markets/equities/us-index/e-mini-nasdaq-100.quotes.html");
    if (root == QLatin1String("CL"))
        return QStringLiteral("https://www.cmegroup.com/markets/energy/crude-oil/light-sweet-crude.quotes.html");
    if (root == QLatin1String("GC"))
        return QStringLiteral("https://www.cmegroup.com/markets/metals/precious/gold.quotes.html");
    if (root == QLatin1String("6E"))
        return QStringLiteral("https://www.cmegroup.com/markets/fx/g10/euro-fx.quotes.html");
    if (root == QLatin1String("6J"))
        return QStringLiteral("https://www.cmegroup.com/markets/fx/g10/japanese-yen.quotes.html");
    if (root == QLatin1String("6B"))
        return QStringLiteral("https://www.cmegroup.com/markets/fx/g10/british-pound.quotes.html");
    if (root == QLatin1String("6A"))
        return QStringLiteral("https://www.cmegroup.com/markets/fx/g10/australian-dollar.quotes.html");
    if (root == QLatin1String("6C"))
        return QStringLiteral("https://www.cmegroup.com/markets/fx/g10/canadian-dollar.quotes.html");
    if (root == QLatin1String("6S"))
        return QStringLiteral("https://www.cmegroup.com/markets/fx/g10/swiss-franc.quotes.html");
    if (root == QLatin1String("6N"))
        return QStringLiteral("https://www.cmegroup.com/markets/fx/g10/new-zealand-dollar.quotes.html");
    if (root == QLatin1String("6M"))
        return QStringLiteral("https://www.cmegroup.com/markets/fx/emerging-market/mexican-peso.quotes.html");
    if (asset == QLatin1String("Stock")) {
        if (symbol.size() < 1 || symbol.size() > 5)
            return {};
        for (const QChar mark : symbol) {
            if (!mark.isLetter())
                return {};
        }
        return QStringLiteral("https://www.nasdaq.com/market-activity/stocks/") + symbol.toLower();
    }
    return {};
}

QString homeUrlFor(const QString &asset) {
    if (asset == QLatin1String("Forex"))
        return QStringLiteral("https://www.cmegroup.com/markets/fx.html");
    if (asset == QLatin1String("Future"))
        return QStringLiteral("https://www.cmegroup.com/markets.html");
    if (asset == QLatin1String("Stock"))
        return QStringLiteral("https://www.nasdaq.com/market-activity/stocks");
    if (asset == QLatin1String("Dex"))
        return QStringLiteral("https://dexscreener.com");
    return {};
}

QString sessionFor(const QString &market) {
    if (market == QLatin1String("GLBX.MDP3") || market.startsWith(QLatin1String("GLBX")))
        return QStringLiteral("Globex, nearly 23h");
    if (market == QLatin1String("OPRA.PILLAR"))
        return QStringLiteral("09:30–16:15 New York");
    if (market == QLatin1String("XNAS.ITCH") || market == QLatin1String("XBOS.ITCH")
        || market == QLatin1String("EQUS.MINI") || market == QLatin1String("DBEQ.BASIC"))
        return QStringLiteral("09:30–16:00 New York");
    return {};
}

int holdBarsFor(const Desk &desk, int lookback) {
    const int interval = schemaSeconds(desk.schema);
    int hold = qBound(1, desk.holdBars, qMax(1, lookback));
    const qint64 maxHoldSeconds = 3LL * 24 * 3600;
    while (hold > 1 && qint64(hold) * interval > maxHoldSeconds)
        --hold;
    return hold;
}

QString durationText(int seconds) {
    if (seconds <= 0)
        return "0s";
    if (seconds % 86400 == 0)
        return QString::number(seconds / 86400) + "d";
    if (seconds % 3600 == 0)
        return QString::number(seconds / 3600) + "h";
    if (seconds % 60 == 0)
        return QString::number(seconds / 60) + "m";
    return QString::number(seconds) + "s";
}

qint64 replayStartNs(const Desk &desk, const QDateTime &now) {
    const qint64 seconds = qint64(desk.horizonBars + 2) * schemaSeconds(desk.schema);
    return now.toMSecsSinceEpoch() * 1000000LL - seconds * 1000000000LL;
}

struct Cron {
    QString minute, hour, dom, month, dow;
    bool domStar = true;
    bool dowStar = true;
    bool valid = false;
};

static bool validPart(QString part, int min, int max) {
    part = part.trimmed();
    if (part.isEmpty())
        return false;
    const int slash = part.indexOf('/');
    if (slash >= 0) {
        bool ok = false;
        const int step = part.mid(slash + 1).toInt(&ok);
        if (!ok || step <= 0)
            return false;
        part = part.left(slash);
    }
    int lo = min, hi = max;
    if (part != "*") {
        bool okLo = false, okHi = false;
        const int dash = part.indexOf('-');
        if (dash >= 0) {
            lo = part.left(dash).toInt(&okLo);
            hi = part.mid(dash + 1).toInt(&okHi);
        } else {
            lo = hi = part.toInt(&okLo);
            okHi = okLo;
        }
        if (!okLo || !okHi || lo > hi)
            return false;
    }
    return lo >= min && hi <= max;
}

static bool validField(const QString &field, int min, int max) {
    if (field.trimmed().isEmpty())
        return false;
    const QStringList parts = field.split(',');
    if (parts.isEmpty())
        return false;
    for (const QString &part : parts)
        if (!validPart(part, min, max))
            return false;
    return true;
}

static bool matchField(const QString &field, int value, int min, int max) {
    for (QString part : field.split(',')) {
        part = part.trimmed();
        int step = 1;
        const int slash = part.indexOf('/');
        if (slash >= 0) {
            step = part.mid(slash + 1).toInt();
            part = part.left(slash);
            if (step <= 0)
                return false;
        }
        int lo = min, hi = max;
        if (part != "*") {
            const int dash = part.indexOf('-');
            if (dash >= 0) {
                lo = part.left(dash).toInt();
                hi = part.mid(dash + 1).toInt();
            } else {
                lo = hi = part.toInt();
            }
        }
        if (value < lo || value > hi)
            continue;
        if ((value - lo) % step == 0)
            return true;
    }
    return false;
}

static Cron compileCron(const QString &expression) {
    Cron cron;
    const QStringList fields = expression.simplified().split(' ');
    if (fields.size() != 5)
        return cron;
    if (!validField(fields[0], 0, 59) || !validField(fields[1], 0, 23) || !validField(fields[2], 1, 31)
        || !validField(fields[3], 1, 12) || !validField(fields[4], 0, 7))
        return cron;
    cron.minute = fields[0];
    cron.hour = fields[1];
    cron.dom = fields[2];
    cron.month = fields[3];
    cron.dow = fields[4];
    cron.domStar = fields[2].trimmed() == "*";
    cron.dowStar = fields[4].trimmed() == "*";
    cron.valid = true;
    return cron;
}

static bool dowMatches(const Cron &cron, int qtDow) {
    if (matchField(cron.dow, qtDow, 0, 7))
        return true;
    // Cron writes Sunday as both 0 and 7. Qt writes it as 7.
    return qtDow == 7 && matchField(cron.dow, 0, 0, 7);
}

QDateTime nextCron(const QString &expression, const QDateTime &from, bool *ok) {
    const Cron cron = compileCron(expression);
    if (ok)
        *ok = cron.valid;
    QDateTime cursor(from.date(), QTime(from.time().hour(), from.time().minute(), 0), from.timeZone());
    cursor = cursor.addSecs(60);
    if (!cron.valid)
        return cursor;
    // A year of minutes is the longest a five-field expression can stay silent.
    for (int i = 0; i < 366 * 24 * 60; ++i) {
        const bool minute = matchField(cron.minute, cursor.time().minute(), 0, 59);
        const bool hour = matchField(cron.hour, cursor.time().hour(), 0, 23);
        const bool month = matchField(cron.month, cursor.date().month(), 1, 12);
        const bool dom = matchField(cron.dom, cursor.date().day(), 1, 31);
        const bool dow = dowMatches(cron, cursor.date().dayOfWeek());
        // Vixie cron: when both the day-of-month and the weekday are restricted,
        // either one is enough. A star on either side keeps the usual AND.
        const bool day = (!cron.domStar && !cron.dowStar) ? (dom || dow) : (dom && dow);
        if (minute && hour && month && day)
            return cursor;
        cursor = cursor.addSecs(60);
    }
    if (ok)
        *ok = false;
    return from.addSecs(60);
}

bool scoreSeries(const Series &series, const Desk &desk, Signal *signal) {
    const int n = series.bars.size();
    if (n < 9 || !signal)
        return false;
    const int lookback = qMin(desk.horizonBars, n - 1);
    if (lookback < 8)
        return false;

    QVector<double> returns;
    returns.reserve(lookback);
    const int start = n - 1 - lookback;
    const qint64 intervalNs = qint64(schemaSeconds(desk.schema)) * 1000000000LL;
    for (int i = start + 1; i < n; ++i) {
        const Bar &previousBar = series.bars.at(i - 1);
        const Bar &bar = series.bars.at(i);
        if (bar.tsNs - previousBar.tsNs != intervalNs)
            return false;
        const double previous = previousBar.close;
        const double close = bar.close;
        if (!std::isfinite(previous) || !std::isfinite(close) || previous <= 0 || close <= 0)
            return false;
        returns.append(close / previous - 1.0);
    }

    double mean = 0;
    for (double value : returns)
        mean += value;
    mean /= returns.size();
    double variance = 0;
    for (double value : returns) {
        const double delta = value - mean;
        variance += delta * delta;
    }
    const double stdev = returns.size() > 1 ? std::sqrt(variance / (returns.size() - 1)) : 0;
    // With no return variance the t-statistic is undefined; do not manufacture
    // a large score for a perfectly repeated close-to-close drift.
    if (!std::isfinite(stdev) || stdev <= 1e-12)
        return false;
    const double z = (mean / stdev) * std::sqrt(double(returns.size()));
    if (!std::isfinite(z) || std::abs(z) < desk.entryZ)
        return false;

    const int interval = schemaSeconds(desk.schema);
    // A short swing: never plan to sit longer than three days, whatever the
    // bar size. The cron still checks every minute.
    const int hold = holdBarsFor(desk, lookback);
    const double sigma = stdev > 1e-12 ? stdev : std::abs(mean);
    const double price = series.bars.last().close;
    const double stop = price * sigma * std::sqrt(double(hold));
    const double risk = desk.notional * desk.riskFraction;
    if (stop <= 0 || risk <= 0)
        return false;

    signal->side = z > 0 ? QString("Long") : QString("Short");
    signal->market = series.market;
    signal->symbol = series.symbol.isEmpty() ? QString::number(series.instrumentId) : series.symbol;
    signal->pair = series.pair.isEmpty() ? signal->symbol : series.pair;
    signal->units = risk / stop;
    signal->price = price;
    signal->notional = signal->units * price;
    signal->whenNs = series.bars.last().tsNs + qint64(interval) * 1000000000LL;
    signal->lengthSeconds = hold * interval;
    signal->horizon = durationText(lookback * interval);
    signal->length = durationText(signal->lengthSeconds);
    signal->venue = venueFor(series.market);
    signal->access = accessFor(series.market);
    signal->product = productFor(signal->pair, signal->symbol);
    signal->session = sessionFor(series.market);
    signal->asset = assetFor(signal->pair, signal->symbol);
    signal->strength = std::abs(z);
    return true;
}

Slice planStep(const QStringList &markets, const QHash<QString, QStringList> &heard, const Cursor &cursor, int chunk) {
    Slice slice;
    if (markets.isEmpty())
        return slice;
    const int count = markets.size();
    int index = cursor.market % count;
    if (index < 0)
        index += count;
    slice.marketIndex = index;
    slice.market = markets.at(index);
    const QStringList names = heard.value(slice.market);
    const int size = qMax(1, chunk);
    if (names.isEmpty() || cursor.refresh) {
        slice.symbols = QStringList{"ALL_SYMBOLS"};
        slice.next = {index, 0, false};
        return slice;
    }
    int offset = cursor.offset;
    if (offset < 0 || offset >= names.size())
        offset = 0;
    slice.symbols = names.mid(offset, size);
    const int nextOffset = offset + size;
    if (nextOffset >= names.size())
        slice.next = {index + 1, 0, true};
    else
        slice.next = {index, nextOffset, false};
    return slice;
}

Cursor advanceCursor(const Slice &slice, int heardAfter, int marketCount) {
    if (marketCount <= 0)
        return {};
    if (heardAfter <= 0) {
        if (marketCount == 1)
            return {slice.marketIndex, 0, true};
        return {slice.marketIndex + 1, 0, true};
    }
    return slice.next;
}

QString tickKey(const Tick &tick) {
    if (tick.instrumentId != 0)
        return tick.market + ":" + QString::number(tick.instrumentId);
    return tick.market + ":" + tick.symbol;
}

static Series makeSeries(const QString &market, const QString &pair, const QString &symbol, double first, double growth, const QDateTime &now) {
    Series series;
    series.market = market;
    series.pair = pair;
    series.symbol = symbol;
    const Desk desk = defaultDesk();
    const int bars = desk.horizonBars + 1;
    const qint64 end = now.toMSecsSinceEpoch() * 1000000LL;
    const qint64 step = qint64(schemaSeconds(desk.schema)) * 1000000000LL;
    for (int i = 0; i < bars; ++i) {
        Bar bar;
        bar.tsNs = end - (bars - 1 - i) * step;
        const double tapeNoise = 0.0002 * std::sin(i * 1.37);
        bar.close = first * std::pow(growth, i) * (1.0 + tapeNoise);
        series.bars.append(bar);
    }
    return series;
}

QVector<Series> sampleTape(const QDateTime &now) {
    QVector<Series> tape;
    tape.append(makeSeries("GLBX.MDP3", "ES.FUT", "ESZ6", 5000, 1.0012, now));
    tape.append(makeSeries("GLBX.MDP3", "NQ.FUT", "NQZ6", 18000, 1.0012, now));
    tape.append(makeSeries("GLBX.MDP3", "CL.FUT", "CLZ6", 80, 0.9985, now));
    tape.append(makeSeries("GLBX.MDP3", "GC.FUT", "GCZ6", 2400, 0.9985, now));
    // CME currency futures. Spot FX is not on this feed. The quote is dollars
    // per unit of the foreign currency, which is how Globex lists 6E, 6B, 6A, and 6J.
    tape.append(makeSeries("GLBX.MDP3", "6E.FUT", "6EZ6", 1.08, 1.0012, now));
    tape.append(makeSeries("GLBX.MDP3", "6B.FUT", "6BZ6", 1.27, 1.0012, now));
    tape.append(makeSeries("GLBX.MDP3", "6A.FUT", "6AZ6", 0.65, 0.9985, now));
    tape.append(makeSeries("GLBX.MDP3", "6J.FUT", "6JZ6", 0.0067, 0.9985, now));
    Series flat = makeSeries("XNAS.ITCH", "AAPL", "AAPL", 190, 1, now);
    tape.append(flat);
    tape.append(makeSeries("XNAS.ITCH", "MSFT", "MSFT", 420, 1.0012, now));
    tape.append(makeSeries("EQUS.MINI", "QQQ", "QQQ", 480, 1.0008, now));
    tape.append(makeSeries("EQUS.MINI", "SPY", "SPY", 520, 1.0008, now));
    return tape;
}

static QJsonObject signalObject(const Signal &signal) {
    return QJsonObject{
        {"side", signal.side},
        {"market", signal.market},
        {"pair", signal.pair},
        {"instrument", signal.symbol},
        {"units", signal.units},
        {"notional", signal.notional},
        {"price", signal.price},
        {"when", QDateTime::fromMSecsSinceEpoch(signal.whenNs / 1000000, QTimeZone::UTC).toString(Qt::ISODateWithMs)},
        {"whenNs", QString::number(signal.whenNs)},
        {"lengthSeconds", signal.lengthSeconds},
        {"horizon", signal.horizon},
        {"length", signal.length},
        {"venue", signal.venue},
        {"access", signal.access},
        {"product", signal.product},
        {"session", signal.session},
        {"asset", signal.asset},
        {"strength", signal.strength},
        {"snapshot", signal.snapshot},
        {"liquidity", signal.liquidityUsd},
        {"volume", signal.volumeUsd},
        {"hourChange", signal.hourChange},
        {"dayChange", signal.dayChange},
        {"hourKnown", signal.hourKnown},
        {"dayKnown", signal.dayKnown},
    };
}

QByteArray encodeSignals(const QVector<Signal> &rows, const QString &feed, const QString &note, int seen, const QString &next) {
    QJsonArray encoded;
    for (const Signal &signal : rows)
        encoded.append(signalObject(signal));
    const QJsonObject object{
        {"desk", "keystone"},
        {"feed", feed},
        {"note", note},
        {"seen", seen},
        {"next", next},
        {"signals", encoded},
    };
    return QJsonDocument(object).toJson(QJsonDocument::Indented);
}

bool decodeSignals(const QByteArray &bytes, QVector<Signal> *rows, QString *feed, int *seen, QString *error) {
    QJsonParseError parse;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parse);
    const QJsonObject object = document.object();
    if (parse.error != QJsonParseError::NoError || object.value("desk").toString() != "keystone" || !object.value("signals").isArray()) {
        if (error)
            *error = QString("bad desk");
        return false;
    }
    QVector<Signal> decoded;
    for (const QJsonValue &value : object.value("signals").toArray()) {
        const QJsonObject row = value.toObject();
        Signal signal;
        signal.side = row.value("side").toString();
        signal.market = row.value("market").toString();
        signal.pair = row.value("pair").toString();
        signal.symbol = row.value("instrument").toString();
        signal.units = row.value("units").toDouble();
        signal.notional = row.value("notional").toDouble();
        signal.price = row.value("price").toDouble();
        signal.whenNs = row.value("whenNs").toString().toLongLong();
        signal.lengthSeconds = row.value("lengthSeconds").toInt();
        signal.horizon = row.value("horizon").toString();
        signal.length = row.value("length").toString();
        signal.venue = row.value("venue").toString();
        signal.access = row.value("access").toString();
        if (signal.venue.isEmpty())
            signal.venue = venueFor(signal.market);
        if (signal.access.isEmpty())
            signal.access = accessFor(signal.market);
        signal.product = row.value("product").toString();
        signal.session = row.value("session").toString();
        if (signal.product.isEmpty())
            signal.product = productFor(signal.pair, signal.symbol);
        if (signal.session.isEmpty())
            signal.session = sessionFor(signal.market);
        signal.asset = row.value("asset").toString();
        if (signal.asset.isEmpty())
            signal.asset = assetFor(signal.pair, signal.symbol);
        signal.strength = row.value("strength").toDouble();
        signal.snapshot = row.value("snapshot").toBool();
        signal.liquidityUsd = row.value("liquidity").toDouble();
        signal.volumeUsd = row.value("volume").toDouble();
        signal.hourChange = row.value("hourChange").toDouble();
        signal.dayChange = row.value("dayChange").toDouble();
        signal.hourKnown = row.value("hourKnown").toBool();
        signal.dayKnown = row.value("dayKnown").toBool();
        if (signal.side.isEmpty() || signal.symbol.isEmpty())
            continue;
        decoded.append(signal);
    }
    if (rows)
        *rows = decoded;
    if (feed)
        *feed = object.value("feed").toString();
    if (seen)
        *seen = object.value("seen").toInt();
    return true;
}

void Mailbox::push(const Tick &tick, int seriesCap) {
    QMutexLocker lock(&m_mutex);
    const QString key = tickKey(tick);
    auto it = m_pending.find(key);
    if (it == m_pending.end()) {
        if (m_pending.size() >= seriesCap) {
            ++m_dropped;
            return;
        }
        it = m_pending.insert(key, {});
    }
    QVector<Tick> &bars = it.value();
    if (!bars.isEmpty() && tick.tsNs != 0 && bars.last().tsNs == tick.tsNs)
        bars.last() = tick;
    else
        bars.append(tick);
    // Hourly bars for a few days have to fit. The score only looks back across
    // the horizon, so the queue keeps that window and drops the older bars.
    if (bars.size() > 96)
        bars.remove(0, bars.size() - 96);
}

QVector<Tick> Mailbox::take() {
    QMutexLocker lock(&m_mutex);
    QVector<Tick> ticks;
    for (auto it = m_pending.cbegin(); it != m_pending.cend(); ++it)
        ticks += it.value();
    m_pending.clear();
    return ticks;
}

int Mailbox::dropped() const {
    QMutexLocker lock(&m_mutex);
    return m_dropped;
}

void Mailbox::reset() {
    QMutexLocker lock(&m_mutex);
    m_pending.clear();
    m_dropped = 0;
}

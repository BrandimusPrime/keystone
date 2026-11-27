#include "backend.h"

#include "dex.h"
#include "money.h"
#include "sources.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace {

QString defaultStateDir() {
    return QDir::homePath() + "/.local/share/keystone";
}

QString defaultDeskPath() {
    const QString env = qEnvironmentVariable("KEYSTONE_DESK");
    if (!env.isEmpty())
        return env;
    return QDir::homePath() + "/.config/keystone/desk.json";
}

bool writeAtomic(const QString &path, const QByteArray &bytes) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    const QString temporary = path + ".tmp";
    QFile file(temporary);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    if (file.write(bytes) != bytes.size())
        return false;
    file.close();
    // rename(2) replaces an existing file. QFile::rename does not.
    if (std::rename(temporary.toUtf8().constData(), path.toUtf8().constData()) != 0) {
        QFile::remove(path);
        return std::rename(temporary.toUtf8().constData(), path.toUtf8().constData()) == 0;
    }
    return true;
}

} // namespace

Backend::Backend(Launch launch, QObject *parent) : QObject(parent), m_launch(std::move(launch)) {
    if (m_launch.deskPath.isEmpty())
        m_launch.deskPath = defaultDeskPath();
    if (m_launch.stateDir.isEmpty())
        m_launch.stateDir = defaultStateDir();
    m_stateDir = m_launch.stateDir;
    m_signalsPath = m_stateDir + "/signals.json";
    m_key = qEnvironmentVariable("DATABENTO_API_KEY");
    QString deskError;
    m_desk = readDesk(m_launch.deskPath, &deskError);
    if (!deskError.isEmpty())
        m_status = Status::BadFile, m_statusArg = m_launch.deskPath;

    QDir().mkpath(m_stateDir);
    m_lock = std::make_unique<QLockFile>(m_stateDir + "/scan.lock");
    m_lock->setStaleLockTime(90000);
    loadState();
    loadPublished();

    if (m_launch.network) {
        m_worker = new LiveWorker;
        m_worker->moveToThread(&m_thread);
        connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
        connect(m_worker, &LiveWorker::batchReady, this, &Backend::ingestPending);
        connect(m_worker, &LiveWorker::stepFinished, this, &Backend::finishStep);
        connect(m_worker, &LiveWorker::marketsListed, this, &Backend::onMarkets);
        m_thread.start();

        // Its own thread so a DexScreener request cannot sit inside the
        // Databento socket loop and trip that scan's budget timer.
        m_dexFetcher = new DexFetcher;
        m_dexFetcher->moveToThread(&m_dexThread);
        connect(&m_dexThread, &QThread::finished, m_dexFetcher, &QObject::deleteLater);
        connect(m_dexFetcher, &DexFetcher::ready, this, &Backend::onDex);
        m_dexThread.start();

        // H.6 is a monthly release. Its own thread, same as the DEX check,
        // so the zip inflate does not sit on the window thread.
        m_moneyFetcher = new MoneyFetcher;
        m_moneyFetcher->moveToThread(&m_moneyThread);
        connect(&m_moneyThread, &QThread::finished, m_moneyFetcher, &QObject::deleteLater);
        connect(m_moneyFetcher, &MoneyFetcher::ready, this, &Backend::onMoney);
        m_moneyThread.start();

        // Headlines for the overview menus. Same minute as the book, on
        // its own thread, and not turned into a price.
        m_sourceFetcher = new SourceFetcher;
        m_sourceFetcher->moveToThread(&m_sourceThread);
        connect(&m_sourceThread, &QThread::finished, m_sourceFetcher, &QObject::deleteLater);
        connect(m_sourceFetcher, &SourceFetcher::ready, this, &Backend::onSources);
        m_sourceThread.start();
    }

    m_cron.setSingleShot(true);
    connect(&m_cron, &QTimer::timeout, this, &Backend::onCron);
    if (m_launch.loop) {
        QTimer::singleShot(0, this, &Backend::runStep);
        armCron();
    }
}

Backend::~Backend() {
    if (m_worker)
        disconnect(m_worker, nullptr, this, nullptr);
    if (m_dexFetcher)
        disconnect(m_dexFetcher, nullptr, this, nullptr);
    if (m_moneyFetcher)
        disconnect(m_moneyFetcher, nullptr, this, nullptr);
    if (m_sourceFetcher)
        disconnect(m_sourceFetcher, nullptr, this, nullptr);
    if (m_thread.isRunning()) {
        if (m_worker)
            QMetaObject::invokeMethod(m_worker, &LiveWorker::abort, Qt::BlockingQueuedConnection);
        m_thread.quit();
        m_thread.wait(3000);
    }
    if (m_dexThread.isRunning()) {
        if (m_dexFetcher)
            QMetaObject::invokeMethod(m_dexFetcher, &DexFetcher::abort, Qt::BlockingQueuedConnection);
        m_dexThread.quit();
        m_dexThread.wait(3000);
    }
    if (m_moneyThread.isRunning()) {
        if (m_moneyFetcher)
            QMetaObject::invokeMethod(m_moneyFetcher, &MoneyFetcher::abort, Qt::BlockingQueuedConnection);
        m_moneyThread.quit();
        m_moneyThread.wait(3000);
    }
    if (m_sourceThread.isRunning()) {
        if (m_sourceFetcher)
            QMetaObject::invokeMethod(m_sourceFetcher, &SourceFetcher::abort, Qt::BlockingQueuedConnection);
        m_sourceThread.quit();
        m_sourceThread.wait(3000);
    }
}

QString Backend::status() const {
    switch (m_status) {
    case Status::NoSignals:
        return tr("No signals at %1").arg(m_statusArg);
    case Status::BadFile:
        return tr("The file at %1 is not a Keystone desk").arg(m_statusArg);
    case Status::Rejected:
        return tr("Databento rejected the key");
    case Status::NoRoute:
        return tr("No route to %1").arg(m_statusArg);
    case Status::NoMarkets:
        return tr("Databento returned no markets");
    case Status::Binary:
        return tr("Gateway sent binary records. Keystone asked for JSON.");
    case Status::Line:
        return tr("Gateway line is too large.");
    case Status::Gateway:
        return tr("Databento: %1").arg(m_statusArg);
    case Status::None:
        break;
    }
    return {};
}

QString Backend::note() const {
    QString text;
    switch (m_note) {
    case Note::Sample:
        text = tr("Sample tape. Set DATABENTO_API_KEY for live markets.");
        break;
    case Note::NoBars:
        text = tr("%1 sent no bars").arg(m_statusArg);
        break;
    case Note::Dropped:
        text = tr("Dropped %n new instruments", "", m_noteCount);
        break;
    case Note::BadCron:
        text = tr("Cron is not valid. Scanning every minute.");
        break;
    case Note::Busy:
        text = tr("A scan is already running.");
        break;
    case Note::NeedKey:
        text = tr("Listed markets need DATABENTO_API_KEY. No prices are filled in.");
        break;
    case Note::None:
        break;
    }
    if (!m_dex.isEmpty()) {
        if (!text.isEmpty())
            text += QLatin1Char(' ');
        text += tr("%n DexScreener names. The figure is the 6h move. Press 7. A boost is paid placement, not a rank.", "", m_dex.size());
    } else if (m_dexDown) {
        if (!text.isEmpty())
            text += QLatin1Char(' ');
        text += tr("DexScreener did not answer.");
    }
    return text;
}

QString Backend::feedId() const {
    if (m_feedLive)
        return QStringLiteral("databento-live");
    if (m_showingSample)
        return QStringLiteral("sample");
    return QStringLiteral("dexscreener");
}

QString Backend::feed() const {
    QString base;
    if (m_feedLive)
        base = tr("Databento live");
    else if (m_showingSample)
        base = tr("Sample tape");
    else if (!m_dex.isEmpty())
        base = tr("DexScreener");
    else
        base = tr("Live");
    if (m_dex.isEmpty() || base == tr("DexScreener"))
        return base;
    return base + QStringLiteral(" · ") + tr("DexScreener");
}

QString Backend::activity() const {
    if (!m_busy)
        return {};
    if (m_listing)
        return tr("Listing markets");
    if (!m_slice.market.isEmpty())
        return tr("Scanning %1").arg(m_slice.market);
    return {};
}

QString Backend::cadence() const {
    if (m_desk.cron == "*/1 * * * *" || m_desk.cron == "* * * * *")
        return tr("Every minute");
    if (m_desk.cron == "*/5 * * * *")
        return tr("Every 5 minutes");
    return m_desk.cron;
}

QString Backend::barSize() const {
    switch (schemaSeconds(m_desk.schema)) {
    case 3600:
        return tr("Hourly bars");
    case 60:
        return tr("1-minute bars");
    case 86400:
        return tr("Daily bars");
    case 1:
        return tr("1-second bars");
    default:
        return m_desk.schema;
    }
}

QString Backend::venueLabel(const QString &market) const {
    return chipFor(market);
}

QString Backend::holdText() const {
    const int bars = holdBarsFor(m_desk, m_desk.horizonBars);
    return durationText(bars * schemaSeconds(m_desk.schema));
}

QString Backend::horizonText() const {
    return durationText(qMax(0, m_desk.horizonBars) * schemaSeconds(m_desk.schema));
}

void Backend::retranslate() {
    relabelMoney();
    rebuildRows();
    emit changed();
    emit progress();
}

void Backend::primaryAction() {
    m_moneyForce = true;
    m_sourcesForce = true;
    runStep();
}

void Backend::setFilter(const QString &side) {
    const QString next = (side == "Long" || side == "Short") ? side : QString();
    if (next == m_filter)
        return;
    m_filter = next;
    rebuildRows();
    emit changed();
}

void Backend::setMarket(const QString &name) {
    const QString next = (name.isEmpty() || name == QLatin1String("All")) ? QString() : name;
    if (next == m_marketFilter)
        return;
    m_marketFilter = next;
    rebuildRows();
    emit changed();
}

void Backend::setAsset(const QString &asset) {
    const QString next = (asset == QLatin1String("Forex") || asset == QLatin1String("Future")
                          || asset == QLatin1String("Stock") || asset == QLatin1String("Dex"))
        ? asset : QString();
    if (next == m_assetFilter)
        return;
    m_assetFilter = next;
    rebuildRows();
    emit changed();
}

void Backend::nextMarket() {
    QStringList names;
    names.append(QString());
    names += m_markets;
    int index = names.indexOf(m_marketFilter);
    if (index < 0)
        index = 0;
    m_marketFilter = names.at((index + 1) % names.size());
    rebuildRows();
    emit changed();
}

void Backend::previousMarket() {
    QStringList names;
    names.append(QString());
    names += m_markets;
    int index = names.indexOf(m_marketFilter);
    if (index < 0)
        index = 0;
    m_marketFilter = names.at((index - 1 + names.size()) % names.size());
    rebuildRows();
    emit changed();
}

QByteArray Backend::toJson() const {
    QJsonObject object = QJsonDocument::fromJson(
        encodeSignals(m_signals, feedId(), note(), m_seen,
                      m_next.isValid() ? m_next.toUTC().toString(Qt::ISODate) : QString()))
                             .object();
    QJsonArray markets;
    for (const QString &market : m_markets)
        markets.append(market);
    QJsonArray deskMarkets;
    for (const QString &market : m_desk.markets)
        deskMarkets.append(market);
    QJsonArray scanSymbols;
    for (const QString &symbol : m_slice.symbols)
        scanSymbols.append(symbol);
    object.insert("strategy", "drift-tstat-v1");
    object.insert("schema", m_desk.schema);
    object.insert("cron", m_desk.cron);
    object.insert("status", status());
    object.insert("scanMarket", m_slice.market);
    object.insert("scanMarkets", markets);
    object.insert("scanSymbols", scanSymbols);
    object.insert("deskMarkets", deskMarkets);
    object.insert("asOfMs", m_asOfMs);
    object.insert("chunkFrom", m_chunkFrom);
    object.insert("chunkTo", m_chunkTo);
    object.insert("chunkTotal", m_chunkTotal);
    object.insert("busy", m_busy);
    object.insert("live", m_feedLive);
    object.insert("config", QJsonObject{
        {"notional", m_desk.notional},
        {"riskFraction", m_desk.riskFraction},
        {"entryZ", m_desk.entryZ},
        {"horizonBars", m_desk.horizonBars},
        {"holdBars", m_desk.holdBars},
        {"chunk", m_desk.chunk},
        {"seriesCap", m_desk.seriesCap},
    });
    return QJsonDocument(object).toJson(QJsonDocument::Indented);
}

void Backend::armCron() {
    bool ok = false;
    m_next = nextCron(m_desk.cron, QDateTime::currentDateTime(), &ok);
    if (!ok && m_note == Note::None)
        m_note = Note::BadCron;
    const qint64 due = QDateTime::currentDateTime().msecsTo(m_next);
    // QTimer's interval is an int. Far fires re-arm every minute until they are due.
    m_cron.start(int(qBound(qint64(200), due, qint64(60000))));
    emit progress();
}

void Backend::onCron() {
    if (QDateTime::currentDateTime().msecsTo(m_next) <= 200)
        runStep();
    armCron();
}

void Backend::runStep() {
    requestDex();
    requestMoney();
    requestSources();
    // The offscreen grab and the unit tests have no network. They still use
    // the labeled sample tape. A live window never invents those prices.
    if (!m_launch.network) {
        if (m_busy) {
            m_note = Note::Busy;
            emit changed();
            return;
        }
        if (!m_lock->tryLock(0)) {
            m_note = Note::Busy;
            emit changed();
            return;
        }
        m_busy = true;
        m_stepBars = 0;
        runSample();
        return;
    }
    if (m_key.isEmpty()) {
        showLiveGap();
        return;
    }
    if (m_busy) {
        m_note = Note::Busy;
        emit changed();
        return;
    }
    if (!m_lock->tryLock(0)) {
        m_note = Note::Busy;
        emit changed();
        return;
    }
    m_busy = true;
    m_stepBars = 0;
    m_showingSample = false;
    m_feedLive = true;
    if (m_note == Note::Sample || m_note == Note::Busy || m_note == Note::NeedKey)
        m_note = Note::None;
    if (m_markets.isEmpty())
        m_markets = m_desk.markets;
    if (m_markets.isEmpty()) {
        m_listing = true;
        emit progress();
        LiveWorker::Job job;
        job.kind = LiveWorker::Job::Discover;
        job.key = m_key;
        m_worker->post(job);
        return;
    }
    startSlice();
}

void Backend::showLiveGap() {
    m_showingSample = false;
    m_feedLive = false;
    QVector<Signal> keep;
    keep.reserve(m_dex.size());
    for (const Signal &signal : m_signals) {
        if (signal.snapshot || signal.asset == QLatin1String("Dex"))
            keep.append(signal);
    }
    if (keep.size() != m_signals.size()) {
        m_signals = keep;
        m_book.clear();
        m_markets.clear();
        m_seen = 0;
        rebuildRows();
        saveSignals();
    }
    if (m_note != Note::BadCron)
        m_note = Note::NeedKey;
    emit changed();
}

void Backend::runSample() {
    m_showingSample = true;
    m_feedLive = false;
    m_listing = false;
    if (m_note != Note::BadCron)
        m_note = Note::Sample;
    m_markets = {"GLBX.MDP3", "XNAS.ITCH", "EQUS.MINI"};
    m_book.clear();
    QVector<Tick> ticks;
    for (const Series &series : sampleTape()) {
        for (const Bar &bar : series.bars) {
            Tick tick;
            tick.market = series.market;
            tick.pair = series.pair;
            tick.symbol = series.symbol;
            tick.tsNs = bar.tsNs;
            tick.close = bar.close;
            ticks.append(tick);
        }
    }
    ingest(ticks);
    m_slice = {};
    m_chunkFrom = 0;
    m_chunkTo = 0;
    m_chunkTotal = 0;
    publish(true);
    release();
    emit stepFinished();
}

void Backend::startSlice() {
    m_listing = false;
    m_slice = planStep(m_markets, m_heard, m_cursor, m_desk.chunk);
    const QStringList known = m_heard.value(m_slice.market);
    if (m_slice.symbols.size() == 1 && m_slice.symbols.first() == "ALL_SYMBOLS") {
        m_chunkFrom = 0;
        m_chunkTo = 0;
        m_chunkTotal = 0;
    } else {
        m_chunkFrom = m_cursor.offset + 1;
        m_chunkTo = m_cursor.offset + m_slice.symbols.size();
        m_chunkTotal = known.size();
    }
    emit progress();
    LiveWorker::Job job;
    job.kind = LiveWorker::Job::Scan;
    job.dataset = m_slice.market;
    job.symbols = m_slice.symbols;
    job.schema = m_desk.schema;
    job.startNs = replayStartNs(m_desk, QDateTime::currentDateTimeUtc());
    job.budgetMs = 20000;
    job.key = m_key;
    job.seriesCap = m_desk.seriesCap;
    m_worker->post(job);
}

void Backend::onMarkets(const QStringList &markets, const QString &errorCode, const QString &errorArg) {
    m_listing = false;
    if (!errorCode.isEmpty() && markets.isEmpty()) {
        applyStatus(errorCode, errorArg);
        if (errorCode == "rejected") {
            release();
            emit stepFinished();
            return;
        }
        m_markets = fallbackMarkets();
    } else {
        m_markets = markets.isEmpty() ? fallbackMarkets() : markets;
        if (m_status == Status::NoMarkets || m_status == Status::NoRoute)
            m_status = Status::None;
    }
    emit changed();
    startSlice();
}

void Backend::ingestPending() {
    if (!m_worker)
        return;
    ingest(m_worker->takeTicks());
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (m_publishedAt == 0 || now - m_publishedAt >= 300)
        publish(false);
    else
        emit progress();
}

void Backend::finishStep() {
    if (!m_busy || !m_worker)
        return;
    ingest(m_worker->takeTicks());
    QStringList heardSymbols;
    QHash<QString, QString> pairs;
    const QStringList rows = m_worker->heard();
    for (const QString &row : rows) {
        const QString symbol = row.section('\t', 0, 0);
        const QString pair = row.section('\t', 1, 1);
        if (symbol.isEmpty())
            continue;
        heardSymbols.append(symbol);
        if (!pair.isEmpty())
            pairs.insert(symbol, pair);
    }
    QStringList &known = m_heard[m_slice.market];
    QSet<QString> seen(known.begin(), known.end());
    for (const QString &symbol : heardSymbols) {
        if (seen.contains(symbol) || known.size() >= 200000)
            continue;
        known.append(symbol);
        seen.insert(symbol);
    }
    for (auto it = m_book.begin(); it != m_book.end(); ++it) {
        const QString pair = pairs.value(it->symbol);
        if (!pair.isEmpty() && it->pair.isEmpty())
            it->pair = pair;
    }
    const int dropped = m_worker->dropped();
    applyStatus(m_worker->errorCode(), m_worker->errorArg());
    if (m_stepBars == 0 && m_status == Status::None)
        m_note = Note::NoBars, m_statusArg = m_slice.market;
    else if (dropped > 0)
        m_note = Note::Dropped, m_noteCount = dropped;
    else if (m_note == Note::Busy || m_note == Note::NoBars)
        m_note = Note::None;
    m_cursor = advanceCursor(m_slice, known.size(), m_markets.size());
    saveWalk();
    publish(true);
    release();
    emit liveReady();
    emit stepFinished();
}

void Backend::ingest(const QVector<Tick> &ticks) {
    qint64 newest = 0;
    for (const Tick &tick : ticks) {
        if (tick.market.isEmpty())
            continue;
        const QString key = tickKey(tick);
        if (!m_book.contains(key) && m_book.size() >= m_desk.seriesCap) {
            QString oldestKey;
            qint64 oldest = std::numeric_limits<qint64>::max();
            for (auto it = m_book.cbegin(); it != m_book.cend(); ++it) {
                const qint64 ts = it->bars.isEmpty() ? 0 : it->bars.last().tsNs;
                if (ts < oldest) {
                    oldest = ts;
                    oldestKey = it.key();
                }
            }
            if (!oldestKey.isEmpty())
                m_book.remove(oldestKey);
        }
        Series &series = m_book[key];
        series.market = tick.market;
        if (!tick.symbol.isEmpty())
            series.symbol = tick.symbol;
        if (!tick.pair.isEmpty())
            series.pair = tick.pair;
        if (tick.instrumentId != 0)
            series.instrumentId = tick.instrumentId;
        if (tick.close <= 0 || tick.tsNs <= 0)
            continue;
        if (!series.bars.isEmpty() && series.bars.last().tsNs == tick.tsNs)
            series.bars.last() = Bar{tick.tsNs, tick.close};
        else if (series.bars.isEmpty() || tick.tsNs > series.bars.last().tsNs)
            series.bars.append(Bar{tick.tsNs, tick.close});
        const int keep = qMax(m_desk.horizonBars + 2, 16);
        if (series.bars.size() > keep)
            series.bars.remove(0, series.bars.size() - keep);
        newest = qMax(newest, tick.tsNs / 1000000);
        ++m_stepBars;
    }
    if (newest > 0)
        m_asOfMs = double(newest);
    m_seen = m_book.size();
}

void Backend::publish(bool force) {
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    QVector<Signal> scored;
    for (const Series &series : m_book) {
        Signal signal;
        if (!scoreSeries(series, m_desk, &signal))
            continue;
        const qint64 expires = signal.whenNs / 1000000 + qint64(signal.lengthSeconds) * 1000;
        if (expires < nowMs)
            continue;
        scored.append(signal);
    }
    std::sort(scored.begin(), scored.end(), [](const Signal &a, const Signal &b) {
        if (a.strength != b.strength)
            return a.strength > b.strength;
        if (a.symbol != b.symbol)
            return a.symbol < b.symbol;
        return a.market < b.market;
    });
    // Dex rows stay after the scored book. A percent and a t-stat are not one scale.
    QString fingerprint;
    for (const Signal &signal : scored)
        fingerprint += signal.side + signal.symbol + signal.market + QString::number(int(signal.strength * 10));
    for (const Signal &signal : m_dex)
        fingerprint += signal.side + signal.symbol + signal.market + QString::number(int(signal.strength * 10));
    m_signals = scored;
    m_signals += m_dex;
    m_haveFresh = true;
    const bool changedBook = fingerprint != m_fingerprint;
    m_fingerprint = fingerprint;
    if (changedBook || force) {
        rebuildRows();
        saveSignals();
        emit changed();
    }
    m_publishedAt = nowMs;
    emit progress();
}

void Backend::rebuildRows() {
    m_rows.clear();
    m_longCount = 0;
    m_shortCount = 0;
    m_longNotional = 0;
    m_shortNotional = 0;
    QSet<QString> scored;
    QVector<Signal> visible;
    for (const Signal &signal : m_signals) {
        if (!m_marketFilter.isEmpty() && signal.market != m_marketFilter)
            continue;
        const QString asset = signal.asset.isEmpty() ? assetFor(signal.pair, signal.symbol) : signal.asset;
        if (!m_assetFilter.isEmpty() && asset != m_assetFilter)
            continue;
        if (signal.side == QLatin1String("Long")) {
            ++m_longCount;
            m_longNotional += signal.notional;
        } else if (signal.side == QLatin1String("Short")) {
            ++m_shortCount;
            m_shortNotional += signal.notional;
        }
        scored.insert(signal.market + QLatin1Char('\t') + signal.symbol);
        if (!m_filter.isEmpty() && signal.side != m_filter)
            continue;
        visible.append(signal);
    }
    double maxStat = 0;
    double maxPercent = 0;
    for (const Signal &signal : visible) {
        if (signal.snapshot)
            maxPercent = qMax(maxPercent, signal.strength);
        else
            maxStat = qMax(maxStat, signal.strength);
    }
    for (const Signal &signal : visible) {
        const QString venue = signal.venue.isEmpty() ? venueFor(signal.market) : signal.venue;
        const QString access = signal.access.isEmpty() ? accessFor(signal.market) : signal.access;
        const QString product = signal.product.isEmpty() ? productFor(signal.pair, signal.symbol) : signal.product;
        const QString session = signal.session.isEmpty() ? sessionFor(signal.market) : signal.session;
        QString productText = product;
        if (product == QLatin1String("WTI crude"))
            productText = tr("WTI crude");
        else if (product == QLatin1String("Gold"))
            productText = tr("Gold");
        else if (product == QLatin1String("Nasdaq-100 ETF"))
            productText = tr("Nasdaq-100 ETF");
        else if (product == QLatin1String("S&P 500 ETF"))
            productText = tr("S&P 500 ETF");
        else if (product == QLatin1String("EUR/USD futures"))
            productText = tr("EUR/USD futures");
        else if (product == QLatin1String("JPY/USD futures"))
            productText = tr("JPY/USD futures");
        else if (product == QLatin1String("GBP/USD futures"))
            productText = tr("GBP/USD futures");
        else if (product == QLatin1String("AUD/USD futures"))
            productText = tr("AUD/USD futures");
        else if (product == QLatin1String("CAD/USD futures"))
            productText = tr("CAD/USD futures");
        else if (product == QLatin1String("CHF/USD futures"))
            productText = tr("CHF/USD futures");
        else if (product == QLatin1String("NZD/USD futures"))
            productText = tr("NZD/USD futures");
        else if (product == QLatin1String("MXN/USD futures"))
            productText = tr("MXN/USD futures");
        QString sessionText = session;
        if (session == QLatin1String("Globex, nearly 23h"))
            sessionText = tr("Globex, nearly 23h");
        else if (session == QLatin1String("09:30–16:00 New York"))
            sessionText = tr("09:30–16:00 New York");
        else if (session == QLatin1String("09:30–16:15 New York"))
            sessionText = tr("09:30–16:15 New York");
        else if (session == QLatin1String("6h move"))
            sessionText = tr("6h move");
        QString venueText = venue;
        if (venue == QLatin1String("US equities"))
            venueText = tr("US equities");
        else if (venue == QLatin1String("US options"))
            venueText = tr("US options");
        const QString asset = signal.asset.isEmpty() ? assetFor(signal.pair, signal.symbol) : signal.asset;
        QString platform = tr("Listing exchange");
        if (signal.snapshot || asset == QLatin1String("Dex"))
            platform = access;
        else if (access == QLatin1String("Futures account"))
            platform = tr("Futures account");
        else if (access == QLatin1String("Stock account"))
            platform = tr("Stock account");
        else if (access == QLatin1String("Options account"))
            platform = tr("Options account");
        const double scale = signal.snapshot ? maxPercent : maxStat;
        // A single DEX print can be thousands of percent. Log keeps the other
        // bars visible. The number on the card stays the raw percent.
        double relative = 0;
        if (scale > 0) {
            if (signal.snapshot)
                relative = std::log1p(signal.strength) / std::log1p(scale);
            else
                relative = signal.strength / scale;
        }
        m_rows.append(QVariantMap{
            {"side", signal.side},
            {"symbol", signal.symbol},
            {"pair", signal.pair},
            {"product", productText},
            {"asset", asset},
            {"market", signal.market},
            {"venue", venueText},
            {"platform", platform},
            {"session", sessionText},
            {"units", signal.units},
            {"notional", signal.notional},
            {"price", signal.price},
            {"whenMs", double(signal.whenNs / 1000000)},
            {"horizon", signal.horizon},
            {"length", signal.length},
            {"strength", signal.strength},
            {"relative", relative},
            {"snapshot", signal.snapshot},
            {"liquidity", signal.liquidityUsd},
            {"volume", signal.volumeUsd},
            {"hourChange", signal.hourChange},
            {"dayChange", signal.dayChange},
            {"hourKnown", signal.hourKnown},
            {"dayKnown", signal.dayKnown},
        });
    }
    QStringList quiet;
    for (const Series &series : m_book) {
        if (series.symbol.isEmpty())
            continue;
        if (!m_marketFilter.isEmpty() && series.market != m_marketFilter)
            continue;
        if (!m_assetFilter.isEmpty() && assetFor(series.pair, series.symbol) != m_assetFilter)
            continue;
        if (scored.contains(series.market + QLatin1Char('\t') + series.symbol))
            continue;
        if (!quiet.contains(series.symbol))
            quiet.append(series.symbol);
    }
    quiet.sort();
    m_quiet = quiet.join(QStringLiteral(", "));

    // The band is the whole book. Chips filter the cards, not this read.
    // The side is the count of these prints. Headlines are attached on the
    // same refresh and are not part of the count.
    struct ClassBucket {
        const char *id;
        const char *name;
        int longs = 0;
        int shorts = 0;
        double best = -1;
        QString lead;
        QVariantList sources;
        int more = 0;
    };
    ClassBucket buckets[4] = {
        {"Forex", "Forex", 0, 0, -1, {}, {}, 0},
        {"Future", "Futures", 0, 0, -1, {}, {}, 0},
        {"Stock", "Stocks", 0, 0, -1, {}, {}, 0},
        {"Dex", "Dex", 0, 0, -1, {}, {}, 0},
    };
    for (const Signal &signal : m_signals) {
        const QString asset = signal.asset.isEmpty() ? assetFor(signal.pair, signal.symbol) : signal.asset;
        int index = -1;
        if (asset == QLatin1String("Forex"))
            index = 0;
        else if (asset == QLatin1String("Future"))
            index = 1;
        else if (asset == QLatin1String("Stock"))
            index = 2;
        else if (asset == QLatin1String("Dex"))
            index = 3;
        if (index < 0)
            continue;
        ClassBucket &bucket = buckets[index];
        if (signal.side == QLatin1String("Long"))
            ++bucket.longs;
        else if (signal.side == QLatin1String("Short"))
            ++bucket.shorts;
        if (signal.strength > bucket.best) {
            bucket.best = signal.strength;
            bucket.lead = signal.symbol;
        }
        if (bucket.sources.size() >= 8) {
            ++bucket.more;
            continue;
        }
        bucket.sources.append(QVariantMap{
            {"symbol", signal.symbol},
            {"side", signal.side},
            {"figure", signal.strength},
            {"snapshot", signal.snapshot},
            {"url", sourceUrlFor(asset, signal.pair, signal.symbol, signal.sourceUrl)},
        });
    }
    m_classes.clear();
    for (const ClassBucket &bucket : buckets) {
        const int total = bucket.longs + bucket.shorts;
        QString direction = QStringLiteral("Quiet");
        if (total > 0 && bucket.longs > bucket.shorts)
            direction = QStringLiteral("Long");
        else if (total > 0 && bucket.shorts > bucket.longs)
            direction = QStringLiteral("Short");
        else if (total > 0)
            direction = QStringLiteral("Flat");
        const QString id = QString::fromUtf8(bucket.id);
        m_classes.append(QVariantMap{
            {"id", id},
            {"name", tr(bucket.name)},
            {"longs", bucket.longs},
            {"shorts", bucket.shorts},
            {"direction", direction},
            {"lead", bucket.lead},
            {"bias", total ? double(bucket.longs - bucket.shorts) / double(total) : 0},
            {"sources", bucket.sources},
            {"more", bucket.more},
            {"home", homeUrlFor(id)},
            {"homeTitle", homeTitle(id)},
            {"reading", m_reading.value(id)},
            {"boardAsOf", m_boardAsOf.value(id)},
            {"articlesDown", !m_launch.network || m_sourcesDown},
        });
    }
}

QString Backend::homeTitle(const QString &id) const {
    if (id == QLatin1String("Forex"))
        return tr("CME FX markets");
    if (id == QLatin1String("Future"))
        return tr("CME markets");
    if (id == QLatin1String("Stock"))
        return tr("Nasdaq market activity");
    if (id == QLatin1String("Dex"))
        return tr("DexScreener");
    return {};
}

void Backend::applyStatus(const QString &code, const QString &arg) {
    if (code.isEmpty() || code == "aborted")
        return;
    m_statusArg = arg;
    if (code == "rejected")
        m_status = Status::Rejected;
    else if (code == "route")
        m_status = Status::NoRoute;
    else if (code == "binary")
        m_status = Status::Binary;
    else if (code == "line")
        m_status = Status::Line;
    else if (code == "empty")
        m_status = Status::NoMarkets;
    else if (code == "gateway")
        m_status = Status::Gateway;
}

void Backend::loadState() {
    QFile cursorFile(m_stateDir + "/cursor.json");
    if (cursorFile.open(QIODevice::ReadOnly)) {
        const QJsonObject object = QJsonDocument::fromJson(cursorFile.readAll()).object();
        m_cursor.market = object.value("market").toInt();
        m_cursor.offset = object.value("offset").toInt();
        m_cursor.refresh = object.value("refresh").toBool(true);
    }
    QFile heardFile(m_stateDir + "/instruments.json");
    if (!heardFile.open(QIODevice::ReadOnly))
        return;
    const QJsonObject object = QJsonDocument::fromJson(heardFile.readAll()).object();
    for (auto it = object.begin(); it != object.end(); ++it) {
        QStringList symbols;
        for (const QJsonValue &value : it.value().toArray()) {
            const QString symbol = value.toString();
            if (!symbol.isEmpty())
                symbols.append(symbol);
        }
        if (!symbols.isEmpty())
            m_heard.insert(it.key(), symbols);
    }
}

void Backend::loadPublished() {
    QFile file(m_signalsPath);
    if (!file.exists()) {
        if (m_launch.requireBook) {
            m_status = Status::NoSignals;
            m_statusArg = m_signalsPath;
        }
        return;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        m_status = Status::BadFile;
        m_statusArg = m_signalsPath;
        return;
    }
    QVector<Signal> loaded;
    QString feed;
    int seen = 0;
    QString error;
    if (!decodeSignals(file.readAll(), &loaded, &feed, &seen, &error)) {
        m_status = Status::BadFile;
        m_statusArg = m_signalsPath;
        return;
    }
    QVector<Signal> scored;
    for (const Signal &signal : loaded) {
        if (signal.snapshot || signal.asset == QLatin1String("Dex"))
            m_dex.append(signal);
        else
            scored.append(signal);
    }
    // A saved sample tape is not a market. The live window keeps real snapshots only.
    const bool dropSample = feed == QLatin1String("sample") && m_launch.network && m_key.isEmpty();
    if (dropSample) {
        scored.clear();
        m_note = Note::NeedKey;
        m_seen = 0;
    } else {
        m_seen = seen;
    }
    m_signals = scored;
    m_signals += m_dex;
    m_feedLive = !dropSample && feed == QLatin1String("databento-live");
    m_haveFresh = true;
    double newest = 0;
    for (const Signal &signal : m_signals)
        newest = qMax(newest, double(signal.whenNs / 1000000));
    m_asOfMs = newest;
    QStringList markets;
    for (const Signal &signal : scored)
        if (!signal.market.isEmpty() && !markets.contains(signal.market))
            markets.append(signal.market);
    if (m_markets.isEmpty())
        m_markets = markets;
    rebuildRows();
    if (dropSample)
        saveSignals();
}

void Backend::saveSignals() {
    const QString next = m_next.isValid() ? m_next.toUTC().toString(Qt::ISODate) : QString();
    writeAtomic(m_signalsPath, encodeSignals(m_signals, feedId(), note(), m_seen, next));
}

void Backend::saveWalk() {
    writeAtomic(m_stateDir + "/cursor.json", QJsonDocument(QJsonObject{
        {"market", m_cursor.market},
        {"offset", m_cursor.offset},
        {"refresh", m_cursor.refresh},
    }).toJson(QJsonDocument::Indented));
    QJsonObject heard;
    for (auto it = m_heard.cbegin(); it != m_heard.cend(); ++it) {
        QJsonArray symbols;
        for (const QString &symbol : it.value())
            symbols.append(symbol);
        heard.insert(it.key(), symbols);
    }
    writeAtomic(m_stateDir + "/instruments.json", QJsonDocument(heard).toJson(QJsonDocument::Indented));
}

QString Backend::moneyLabel(const QString &id) const {
    if (id == QLatin1String("MCU.M"))
        return tr("Currency");
    if (id == QLatin1String("MDD.M"))
        return tr("Demand deposits");
    if (id == QLatin1String("MDL.M"))
        return tr("Other liquid deposits");
    if (id == QLatin1String("MDTS.M"))
        return tr("Small time deposits");
    if (id == QLatin1String("MMFGB.M"))
        return tr("Retail money funds");
    return id;
}

void Backend::relabelMoney() {
    if (!m_money.value(QStringLiteral("ready")).toBool())
        return;
    QVariantList parts = m_money.value(QStringLiteral("parts")).toList();
    for (QVariant &value : parts) {
        QVariantMap part = value.toMap();
        part.insert(QStringLiteral("name"), moneyLabel(part.value(QStringLiteral("id")).toString()));
        value = part;
    }
    m_money.insert(QStringLiteral("parts"), parts);
}

void Backend::requestMoney() {
    if (!m_moneyFetcher)
        return;
    if (m_moneyBusy) {
        if (m_moneyForce)
            m_moneyQueued = true;
        return;
    }
    // A miss waits six hours too. Refresh sets the force flag and fetches now.
    const bool fresh = m_moneyAt.isValid() && m_moneyAt.secsTo(QDateTime::currentDateTimeUtc()) < 6 * 3600;
    if (!m_moneyForce && fresh)
        return;
    m_moneyForce = false;
    m_moneyBusy = true;
    m_moneyAt = QDateTime::currentDateTimeUtc();
    QMetaObject::invokeMethod(m_moneyFetcher, &MoneyFetcher::fetch, Qt::QueuedConnection);
}

void Backend::pumpMoney() {
    if (!m_moneyQueued)
        return;
    m_moneyQueued = false;
    m_moneyForce = true;
    requestMoney();
}

void Backend::onMoney(const QByteArray &json, bool ok) {
    m_moneyBusy = false;
    m_moneyAt = QDateTime::currentDateTimeUtc();
    if (!ok) {
        if (!m_money.value(QStringLiteral("ready")).toBool()) {
            m_money = QVariantMap{
                {QStringLiteral("ready"), false},
                {QStringLiteral("down"), true},
            };
            emit changed();
        }
        pumpMoney();
        return;
    }
    const QJsonObject object = QJsonDocument::fromJson(json).object();
    const QJsonArray incoming = object.value(QStringLiteral("parts")).toArray();
    if (object.isEmpty() || incoming.isEmpty()) {
        if (!m_money.value(QStringLiteral("ready")).toBool()) {
            m_money = QVariantMap{
                {QStringLiteral("ready"), false},
                {QStringLiteral("down"), true},
            };
            emit changed();
        }
        pumpMoney();
        return;
    }
    QVariantList parts;
    for (const QJsonValue &value : incoming) {
        const QJsonObject part = value.toObject();
        const QString id = part.value(QStringLiteral("id")).toString();
        parts.append(QVariantMap{
            {QStringLiteral("id"), id},
            {QStringLiteral("name"), moneyLabel(id)},
            {QStringLiteral("billions"), part.value(QStringLiteral("billions")).toDouble()},
            {QStringLiteral("month"), part.value(QStringLiteral("month")).toDouble()},
            {QStringLiteral("year"), part.value(QStringLiteral("year")).toDouble()},
            {QStringLiteral("yearKnown"), part.value(QStringLiteral("yearKnown")).toBool()},
        });
    }
    m_money = QVariantMap{
        {QStringLiteral("ready"), true},
        {QStringLiteral("down"), false},
        {QStringLiteral("asOf"), object.value(QStringLiteral("asOf")).toString()},
        {QStringLiteral("level"), object.value(QStringLiteral("level")).toDouble()},
        {QStringLiteral("month"), object.value(QStringLiteral("month")).toDouble()},
        {QStringLiteral("year"), object.value(QStringLiteral("year")).toDouble()},
        {QStringLiteral("yearKnown"), object.value(QStringLiteral("yearKnown")).toBool()},
        {QStringLiteral("parts"), parts},
    };
    emit changed();
    emit liveReady();
    pumpMoney();
}

void Backend::requestSources() {
    if (!m_sourceFetcher)
        return;
    if (m_sourcesBusy) {
        if (m_sourcesForce)
            m_sourcesQueued = true;
        return;
    }
    const bool fresh = m_sourcesAt.isValid() && m_sourcesAt.secsTo(QDateTime::currentDateTimeUtc()) < 15 * 60;
    if (!m_sourcesForce && fresh)
        return;
    m_sourcesForce = false;
    m_sourcesBusy = true;
    m_sourcesAt = QDateTime::currentDateTimeUtc();
    QMetaObject::invokeMethod(m_sourceFetcher, &SourceFetcher::fetch, Qt::QueuedConnection);
}

void Backend::pumpSources() {
    if (!m_sourcesQueued)
        return;
    m_sourcesQueued = false;
    m_sourcesForce = true;
    requestSources();
}

void Backend::onSources(const QByteArray &json, bool ok) {
    m_sourcesBusy = false;
    m_sourcesAt = QDateTime::currentDateTimeUtc();
    if (!ok) {
        m_sourcesDown = m_reading.isEmpty();
        rebuildRows();
        emit changed();
        pumpSources();
        return;
    }
    const QJsonObject object = QJsonDocument::fromJson(json).object();
    if (object.isEmpty()) {
        m_sourcesDown = m_reading.isEmpty();
        rebuildRows();
        emit changed();
        pumpSources();
        return;
    }
    QHash<QString, QVariantList> reading;
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (!it.value().isArray())
            continue;
        QVariantList list;
        for (const QJsonValue &value : it.value().toArray()) {
            const QJsonObject article = value.toObject();
            const QString title = article.value(QStringLiteral("title")).toString();
            const QString url = article.value(QStringLiteral("url")).toString();
            if (title.isEmpty() || !url.startsWith(QLatin1String("https://")))
                continue;
            list.append(QVariantMap{{QStringLiteral("title"), title}, {QStringLiteral("url"), url}});
        }
        if (!list.isEmpty())
            reading.insert(it.key(), list);
    }
    if (reading.isEmpty()) {
        m_sourcesDown = m_reading.isEmpty();
    } else {
        QHash<QString, QString> asOf;
        const QJsonObject stamps = object.value(QStringLiteral("asOf")).toObject();
        for (auto it = stamps.begin(); it != stamps.end(); ++it) {
            const QString text = it.value().toString().simplified();
            if (!text.isEmpty() && reading.contains(it.key()))
                asOf.insert(it.key(), text);
        }
        m_reading = reading;
        m_boardAsOf = asOf;
        m_sourcesDown = false;
    }
    rebuildRows();
    emit changed();
    pumpSources();
}

void Backend::requestDex() {
    if (!m_dexFetcher)
        return;
    if (m_dexBusy) {
        m_dexQueued = true;
        return;
    }
    m_dexBusy = true;
    QMetaObject::invokeMethod(m_dexFetcher, &DexFetcher::fetch, Qt::QueuedConnection);
}

void Backend::finishDex() {
    if (m_dexQueued) {
        m_dexQueued = false;
        requestDex();
        return;
    }
    emit liveReady();
}

void Backend::onDex(const QByteArray &body, bool ok) {
    m_dexBusy = false;
    if (!ok) {
        m_dexDown = m_dex.isEmpty();
        emit changed();
        finishDex();
        return;
    }
    const QVector<Signal> rows = parseDexPairs(body, QDateTime::currentDateTimeUtc());
    if (rows.isEmpty()) {
        // A quiet answer keeps the last good pairs. An empty first answer is a miss.
        m_dexDown = m_dex.isEmpty();
        emit changed();
        finishDex();
        return;
    }
    m_dex = rows;
    m_dexDown = false;
    qint64 newest = 0;
    for (const Signal &signal : rows)
        newest = std::max(newest, signal.whenNs / 1000000);
    if (newest > 0)
        m_asOfMs = double(newest);
    publish(true);
    finishDex();
}

void Backend::release() {
    m_busy = false;
    m_listing = false;
    if (m_lock)
        m_lock->unlock();
    emit progress();
}

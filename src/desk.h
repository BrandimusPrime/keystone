#pragma once

#include <QDateTime>
#include <QHash>
#include <QMutex>
#include <QString>
#include <QStringList>
#include <QVector>

// One close. The desk only needs the close: the signal is the drift of closes.
struct Bar {
    qint64 tsNs = 0;
    double close = 0;
};

// One instrument's recent bars, keyed by market plus instrument id when the
// gateway has named one, otherwise by market plus symbol.
struct Series {
    QString market;
    QString pair;
    QString symbol;
    quint32 instrumentId = 0;
    QVector<Bar> bars;
};

// A signal the desk will show. It describes a position. It is not an order.
struct Signal {
    QString side;
    QString market;
    QString pair;
    QString symbol;
    double units = 0;
    double notional = 0;
    double price = 0;
    qint64 whenNs = 0;
    int lengthSeconds = 0;
    QString horizon;
    QString length;
    QString venue;
    QString access;
    QString product;
    QString session;
    QString asset;
    double strength = 0;
    // A DexScreener snapshot. Strength is a percent, not a t-stat, and the
    // size fields stay zero: liquidity and volume are not a position.
    bool snapshot = false;
    double liquidityUsd = 0;
    double volumeUsd = 0;
    double hourChange = 0;
    double dayChange = 0;
    bool hourKnown = false;
    bool dayKnown = false;
    // Public page for this print, when the venue has one. Empty means no link.
    QString sourceUrl;
};

// The scan schedule and the position rules. Empty `markets` means ask
// Databento for every dataset, then walk them.
struct Desk {
    // The check is every minute. The bars are hourly, so a position is a
    // short swing: the lookback is two days and the hold is 16 hours.
    QString cron = "*/1 * * * *";
    QString schema = "ohlcv-1h";
    double notional = 10000;
    double riskFraction = 0.01;
    double entryZ = 1.0;
    int horizonBars = 48;
    int holdBars = 16;
    int chunk = 500;
    int seriesCap = 8192;
    QStringList markets;
};

// Where the walk is. `refresh` asks the gateway for every instrument once
// before paging through the names it has already heard.
struct Cursor {
    int market = 0;
    int offset = 0;
    bool refresh = true;
};

struct Slice {
    int marketIndex = 0;
    QString market;
    QStringList symbols;
    Cursor next;
};

// One live event after it has been reduced to what the desk stores.
struct Tick {
    QString market;
    QString pair;
    QString symbol;
    quint32 instrumentId = 0;
    qint64 tsNs = 0;
    double close = 0;
};

Desk defaultDesk();
// Missing file yields the defaults. A present file that is not a desk sets `error`.
Desk readDesk(const QString &path, QString *error = nullptr);

int schemaSeconds(const QString &schema);
QString durationText(int seconds);
// Listing venue, the account that can trade it, and a short chip label.
QString venueFor(const QString &market);
QString accessFor(const QString &market);
QString chipFor(const QString &market);
QString productFor(const QString &pair, const QString &symbol);
QString sessionFor(const QString &market);
// A public page for this print. `page` is used only when it is a DexScreener
// https URL. Unknown contracts get no link.
QString sourceUrlFor(const QString &asset, const QString &pair, const QString &symbol, const QString &page = {});
QString homeUrlFor(const QString &asset);
// "Forex" for CME currency futures, "Future" for other futures, "Stock" otherwise.
QString assetFor(const QString &pair, const QString &symbol);
// Hold bars after the three-day cap. `lookback` is the bars actually in hand.
int holdBarsFor(const Desk &desk, int lookback);
qint64 replayStartNs(const Desk &desk, const QDateTime &now);

// The next fire strictly after `from`. Invalid expressions set `*ok` false and
// return one minute ahead, which is also what the desk falls back to.
QDateTime nextCron(const QString &expression, const QDateTime &from, bool *ok = nullptr);

bool scoreSeries(const Series &series, const Desk &desk, Signal *signal);

// The next chunk of the walk. An empty symbol list is never returned:
// "ALL_SYMBOLS" is the chunk that asks the gateway for the whole dataset.
Slice planStep(const QStringList &markets, const QHash<QString, QStringList> &heard, const Cursor &cursor, int chunk);

// `heardAfter` is how many names that market has once the step's mappings are
// folded in. A silent step moves on so one closed venue cannot stall the loop.
Cursor advanceCursor(const Slice &slice, int heardAfter, int marketCount);

QString tickKey(const Tick &tick);
QVector<Series> sampleTape(const QDateTime &now = QDateTime::currentDateTimeUtc());

QByteArray encodeSignals(const QVector<Signal> &rows, const QString &feed, const QString &note, int seen, const QString &next);
bool decodeSignals(const QByteArray &bytes, QVector<Signal> *rows, QString *feed, int *seen, QString *error);

// Newest bar for a timestamp replaces the one already queued. A new instrument
// past `seriesCap` is counted and dropped, so the socket thread never blocks
// on the window. Monstar's Rex mailbox does the same with size, theme, and a
// capped input queue: keep the latest, drop the overflow, flush once.
class Mailbox {
public:
    void push(const Tick &tick, int seriesCap);
    QVector<Tick> take();
    int dropped() const;
    void reset();

private:
    mutable QMutex m_mutex;
    QHash<QString, QVector<Tick>> m_pending;
    int m_dropped = 0;
};

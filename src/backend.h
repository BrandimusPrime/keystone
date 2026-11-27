#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QLockFile>
#include <QObject>
#include <QThread>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <memory>

#include "desk.h"
#include "feed.h"

class DexFetcher;
class MoneyFetcher;
class SourceFetcher;

// How a process opens the desk. It lives outside Backend: a default argument
// inside the class cannot construct a nested type that still has its own
// default member initializers.
struct BackendLaunch {
    QString deskPath;
    QString stateDir;
    bool loop = false;
    bool network = false;
    bool requireBook = false;
};

// The desk: a cron walk over every market and instrument, fed by Databento
// live bars, plus a DexScreener snapshot on the same minute. The window reads
// both. It does not send orders, and it does not score a DEX pair as a t-stat.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString note READ note NOTIFY changed)
    Q_PROPERTY(QString feed READ feed NOTIFY changed)
    Q_PROPERTY(QString activity READ activity NOTIFY progress)
    Q_PROPERTY(QString market READ market NOTIFY changed)
    Q_PROPERTY(QString marketId READ marketId NOTIFY changed)
    Q_PROPERTY(QString assetId READ assetId NOTIFY changed)
    Q_PROPERTY(QString cadence READ cadence NOTIFY changed)
    Q_PROPERTY(QString barSize READ barSize NOTIFY changed)
    Q_PROPERTY(QString filter READ filter NOTIFY changed)
    Q_PROPERTY(QString path READ path CONSTANT)
    Q_PROPERTY(double asOfMs READ asOfMs NOTIFY changed)
    Q_PROPERTY(double nextMs READ nextMs NOTIFY progress)
    Q_PROPERTY(int seen READ seen NOTIFY progress)
    Q_PROPERTY(int signalCount READ signalCount NOTIFY changed)
    Q_PROPERTY(int longCount READ longCount NOTIFY changed)
    Q_PROPERTY(int shortCount READ shortCount NOTIFY changed)
    Q_PROPERTY(double longNotional READ longNotional NOTIFY changed)
    Q_PROPERTY(double shortNotional READ shortNotional NOTIFY changed)
    Q_PROPERTY(QString quiet READ quiet NOTIFY changed)
    Q_PROPERTY(QString holdText READ holdText NOTIFY changed)
    Q_PROPERTY(QString horizonText READ horizonText NOTIFY changed)
    Q_PROPERTY(int chunkFrom READ chunkFrom NOTIFY progress)
    Q_PROPERTY(int chunkTo READ chunkTo NOTIFY progress)
    Q_PROPERTY(int chunkTotal READ chunkTotal NOTIFY progress)
    Q_PROPERTY(bool busy READ busy NOTIFY progress)
    Q_PROPERTY(bool live READ live NOTIFY changed)
    Q_PROPERTY(QString feedId READ feedId NOTIFY changed)
    Q_PROPERTY(QStringList markets READ markets NOTIFY changed)
    Q_PROPERTY(QVariantList rows READ rows NOTIFY changed)
    Q_PROPERTY(QVariantList classes READ classes NOTIFY changed)
    Q_PROPERTY(QVariantMap money READ money NOTIFY changed)

public:
    using Launch = BackendLaunch;

    explicit Backend(Launch launch = {}, QObject *parent = nullptr);
    ~Backend() override;

    QString status() const;
    QString note() const;
    QString feed() const;
    QString activity() const;
    QString market() const { return m_marketFilter.isEmpty() ? tr("All") : m_marketFilter; }
    QString marketId() const { return m_marketFilter; }
    QString assetId() const { return m_assetFilter; }
    QString cadence() const;
    QString barSize() const;
    QString filter() const { return m_filter; }
    QString path() const { return m_signalsPath; }
    double asOfMs() const { return m_asOfMs; }
    double nextMs() const { return m_next.isValid() ? double(m_next.toMSecsSinceEpoch()) : 0; }
    int seen() const { return m_seen; }
    int signalCount() const { return m_rows.size(); }
    int longCount() const { return m_longCount; }
    int shortCount() const { return m_shortCount; }
    double longNotional() const { return m_longNotional; }
    double shortNotional() const { return m_shortNotional; }
    QString quiet() const { return m_quiet; }
    QString holdText() const;
    QString horizonText() const;
    int chunkFrom() const { return m_chunkFrom; }
    int chunkTo() const { return m_chunkTo; }
    int chunkTotal() const { return m_chunkTotal; }
    bool busy() const { return m_busy; }
    bool live() const { return m_feedLive; }
    QString feedId() const;
    QStringList markets() const { return m_markets; }
    QVariantList rows() const { return m_rows; }
    QVariantList classes() const { return m_classes; }
    QVariantMap money() const { return m_money; }

    Q_INVOKABLE void primaryAction();
    Q_INVOKABLE void setFilter(const QString &side);
    Q_INVOKABLE void setMarket(const QString &name);
    Q_INVOKABLE void setAsset(const QString &asset);
    Q_INVOKABLE void nextMarket();
    Q_INVOKABLE void previousMarket();
    Q_INVOKABLE void retranslate();
    Q_INVOKABLE QString venueLabel(const QString &market) const;
    Q_INVOKABLE QByteArray toJson() const;

signals:
    void changed();
    void progress();
    void stepFinished();
    // A live fetch landed. Sample tapes do not emit this.
    void liveReady();

private:
    enum class Status { None, NoSignals, BadFile, Rejected, NoRoute, NoMarkets, Binary, Line, Gateway };
    enum class Note { None, Sample, NoBars, Dropped, BadCron, Busy, NeedKey };

    void armCron();
    void onCron();
    void runStep();
    void runSample();
    void startSlice();
    void onMarkets(const QStringList &markets, const QString &errorCode, const QString &errorArg);
    void ingestPending();
    void finishStep();
    void ingest(const QVector<Tick> &ticks);
    void publish(bool force);
    void rebuildRows();
    void requestDex();
    void onDex(const QByteArray &body, bool ok);
    void finishDex();
    void requestMoney();
    void onMoney(const QByteArray &json, bool ok);
    void pumpMoney();
    void relabelMoney();
    QString moneyLabel(const QString &id) const;
    void requestSources();
    void onSources(const QByteArray &json, bool ok);
    void pumpSources();
    QString homeTitle(const QString &id) const;
    void showLiveGap();
    void applyStatus(const QString &code, const QString &arg);
    void loadState();
    void loadPublished();
    void saveSignals();
    void saveWalk();
    void release();

    Launch m_launch;
    Desk m_desk;
    QString m_key;
    QString m_stateDir;
    QString m_signalsPath;
    QString m_filter;
    QString m_marketFilter;
    QString m_assetFilter;
    QString m_statusArg;
    QString m_fingerprint;
    QStringList m_markets;
    QHash<QString, QStringList> m_heard;
    QHash<QString, Series> m_book;
    QVector<Signal> m_signals;
    QVector<Signal> m_dex;
    QVariantList m_rows;
    QVariantList m_classes;
    Cursor m_cursor;
    Slice m_slice;
    QDateTime m_next;
    QTimer m_cron;
    std::unique_ptr<QLockFile> m_lock;
    LiveWorker *m_worker = nullptr;
    DexFetcher *m_dexFetcher = nullptr;
    MoneyFetcher *m_moneyFetcher = nullptr;
    SourceFetcher *m_sourceFetcher = nullptr;
    QThread m_thread;
    QThread m_dexThread;
    QThread m_moneyThread;
    QThread m_sourceThread;
    Status m_status = Status::None;
    Note m_note = Note::None;
    int m_noteCount = 0;
    int m_seen = 0;
    int m_longCount = 0;
    int m_shortCount = 0;
    double m_longNotional = 0;
    double m_shortNotional = 0;
    QString m_quiet;
    int m_chunkFrom = 0;
    int m_chunkTo = 0;
    int m_chunkTotal = 0;
    int m_stepBars = 0;
    double m_asOfMs = 0;
    bool m_busy = false;
    bool m_listing = false;
    bool m_feedLive = false;
    bool m_haveFresh = false;
    bool m_dexBusy = false;
    bool m_dexQueued = false;
    bool m_dexDown = false;
    bool m_showingSample = false;
    bool m_moneyBusy = false;
    bool m_moneyQueued = false;
    // The first pass, and Refresh, fetch H.6. A later minute does not.
    bool m_moneyForce = true;
    QDateTime m_moneyAt;
    QVariantMap m_money = {{QStringLiteral("ready"), false}, {QStringLiteral("down"), false}};
    bool m_sourcesBusy = false;
    bool m_sourcesQueued = false;
    // The first pass, and Refresh, fetch the venue board. A later minute waits.
    bool m_sourcesForce = true;
    bool m_sourcesDown = false;
    QDateTime m_sourcesAt;
    QHash<QString, QVariantList> m_reading;
    QHash<QString, QString> m_boardAsOf;
    qint64 m_publishedAt = 0;
};

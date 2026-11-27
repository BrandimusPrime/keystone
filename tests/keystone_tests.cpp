#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimeZone>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

#include "backend.h"
#include "desk.h"
#include "dex.h"
#include "feed.h"
#include "money.h"
#include "sources.h"
#include "theme.h"
#include "translator.h"

#include <zlib.h>

class KeystoneTests : public QObject {
    Q_OBJECT

private slots:
    void smoothDriftScoresASide()
    {
        Desk desk;
        Series up = series("GLBX.MDP3", "ES.FUT", "ESZ6", 5000, 1.0012);
        Series down = series("GLBX.MDP3", "CL.FUT", "CLZ6", 80, 0.9985);
        Series flat = series("XNAS.ITCH", "AAPL", "AAPL", 190, 1);
        Signal signal;
        QVERIFY(scoreSeries(up, desk, &signal));
        QCOMPARE(signal.side, QString("Long"));
        QCOMPARE(signal.horizon, QString("2d"));
        QCOMPARE(signal.length, QString("16h"));
        QCOMPARE(signal.venue, QString("CME Globex"));
        QCOMPARE(signal.access, QString("Futures account"));
        QCOMPARE(signal.product, QString("E-mini S&P 500"));
        QCOMPARE(signal.session, QString("Globex, nearly 23h"));
        QVERIFY(signal.lengthSeconds <= 3 * 24 * 3600);
        QVERIFY(signal.units > 0);
        QVERIFY(signal.notional > 0);
        QCOMPARE(signal.whenNs, up.bars.last().tsNs + 3600LL * 1000000000LL);
        QVERIFY(scoreSeries(down, desk, &signal));
        QCOMPARE(signal.side, QString("Short"));
        QVERIFY(!scoreSeries(flat, desk, &signal));

        Series tiny = up;
        tiny.bars.resize(5);
        QVERIFY(!scoreSeries(tiny, desk, &signal));
    }

    void holdStaysInsideAFewDays()
    {
        Desk desk;
        desk.schema = "ohlcv-1d";
        desk.horizonBars = 40;
        desk.holdBars = 30;
        Series row;
        row.market = "XNAS.ITCH";
        row.pair = "QQQ";
        row.symbol = "QQQ";
        const qint64 start = 1764144000000000000LL;
        for (int i = 0; i < 41; ++i) {
            Bar bar;
            bar.tsNs = start + i * 86400LL * 1000000000LL;
            const double tapeNoise = 0.0002 * std::sin(i * 1.37);
            bar.close = 480 * std::pow(1.0012, i) * (1.0 + tapeNoise);
            row.bars.append(bar);
        }
        Signal signal;
        QVERIFY(scoreSeries(row, desk, &signal));
        QCOMPARE(signal.lengthSeconds, 3 * 24 * 3600);
        QCOMPARE(signal.length, QString("3d"));
        QCOMPARE(signal.venue, QString("Nasdaq"));
        QCOMPARE(signal.access, QString("Stock account"));
    }

    void degenerateOrGappedBarsAreNotScored()
    {
        Desk desk;
        Signal signal;
        Series constantDrift;
        constantDrift.market = "GLBX.MDP3";
        constantDrift.pair = "ES.FUT";
        constantDrift.symbol = "ESZ6";
        const qint64 step = qint64(schemaSeconds(desk.schema)) * 1000000000LL;
        for (int i = 0; i < 49; ++i) {
            Bar bar;
            bar.tsNs = 1764144000000000000LL + i * step;
            bar.close = std::ldexp(1.0, i);
            constantDrift.bars.append(bar);
        }
        QVERIFY(!scoreSeries(constantDrift, desk, &signal));

        Series missingMinute = series("GLBX.MDP3", "ES.FUT", "ESZ6", 5000, 1.0012);
        missingMinute.bars.removeAt(20);
        QVERIFY(!scoreSeries(missingMinute, desk, &signal));
    }

    void cronFiresOnTheNextMatchingMinute()
    {
        const QDateTime from(QDate(2026, 11, 26), QTime(15, 30, 1));
        bool ok = false;
        QCOMPARE(nextCron("*/15 * * * *", from, &ok), QDateTime(QDate(2026, 11, 26), QTime(15, 45)));
        QVERIFY(ok);
        QCOMPARE(nextCron("0 0 * * *", from, &ok), QDateTime(QDate(2026, 11, 27), QTime(0, 0)));
        QCOMPARE(nextCron("0 0 * * 1", from, &ok), QDateTime(QDate(2026, 11, 30), QTime(0, 0)));
        QCOMPARE(nextCron("0 0 * * 0", from, &ok), QDateTime(QDate(2026, 11, 29), QTime(0, 0)));
        nextCron("nope", from, &ok);
        QVERIFY(!ok);
        QCOMPARE(schemaSeconds("ohlcv-1s"), 1);
        QCOMPARE(schemaSeconds("ohlcv-1h"), 3600);
        QCOMPARE(durationText(120), QString("2m"));
    }

    void walkCoversEveryMarketThenPagesInstruments()
    {
        const QStringList markets{"GLBX.MDP3", "XNAS.ITCH"};
        QHash<QString, QStringList> heard;
        Slice slice = planStep(markets, heard, {}, 2);
        QCOMPARE(slice.market, QString("GLBX.MDP3"));
        QCOMPARE(slice.symbols, QStringList{"ALL_SYMBOLS"});

        heard["GLBX.MDP3"] = {"A", "B", "C"};
        slice = planStep(markets, heard, slice.next, 2);
        QCOMPARE(slice.symbols, QStringList({"A", "B"}));
        slice = planStep(markets, heard, slice.next, 2);
        QCOMPARE(slice.symbols, QStringList{"C"});
        QCOMPARE(slice.next.market, 1);
        QCOMPARE(slice.next.refresh, true);

        const Cursor skipped = advanceCursor(slice, 0, markets.size());
        QCOMPARE(skipped.market, 1);
        QCOMPARE(skipped.refresh, true);
        const Cursor retry = advanceCursor(slice, 0, 1);
        QCOMPARE(retry.market, slice.marketIndex);
        QCOMPARE(retry.refresh, true);

        const Cursor heardSome = advanceCursor(slice, 3, markets.size());
        QCOMPARE(heardSome.market, slice.next.market);
    }

    void mailboxKeepsTheLatestAndDropsPastTheCap()
    {
        Mailbox mailbox;
        Tick tick;
        tick.market = "GLBX.MDP3";
        tick.symbol = "ESZ6";
        tick.tsNs = 10;
        tick.close = 1;
        mailbox.push(tick, 1);
        tick.close = 2;
        mailbox.push(tick, 1);
        tick.tsNs = 11;
        tick.close = 3;
        mailbox.push(tick, 1);
        const QVector<Tick> taken = mailbox.take();
        QCOMPARE(taken.size(), 2);
        QCOMPARE(taken.first().close, 2.0);
        QCOMPARE(taken.last().close, 3.0);

        Tick other = tick;
        other.symbol = "NQZ6";
        other.tsNs = 12;
        mailbox.push(other, 1);
        Tick dropped = other;
        dropped.symbol = "CLZ6";
        mailbox.push(dropped, 1);
        QCOMPARE(mailbox.dropped(), 1);
        QCOMPARE(mailbox.take().size(), 1);
    }

    void databentoWire()
    {
        QCOMPARE(cramResponse("challenge", "1234567890abcdef1234567890abcdef"),
                 QByteArray("ebf875c141fab38c2b442626fec3e6b2ce824a2ac8bc8f57d46992754767d091-bcdef"));
        QCOMPARE(gatewayHost("GLBX.MDP3"), QString("glbx-mdp3.lsg.databento.com"));
        QCOMPARE(parseControl("cram=challenge|session_id=9").value("cram"), QString("challenge"));
        QCOMPARE(scalePrice(5001000000000.0), 5001.0);
        QCOMPARE(scalePrice(190.25), 190.25);

        const QStringList lines = subscribeLines("ohlcv-1m", "raw_symbol", {"A", "B", "C"}, 99, 2);
        QCOMPARE(lines.size(), 2);
        QVERIFY(lines.at(0).contains("symbols=A,B"));
        QVERIFY(lines.at(0).contains("is_last=0"));
        QVERIFY(lines.at(0).contains("start=99"));
        QVERIFY(lines.at(1).contains("symbols=C"));
        QVERIFY(lines.at(1).contains("is_last=1"));
        QVERIFY(subscribeLines("ohlcv-1m", "raw_symbol", {}, 5, 500).first().contains("ALL_SYMBOLS"));

        const LiveEvent bar = parseLiveLine("{\"instrument_id\":42,\"ts_event\":\"1700000000000000000\",\"close\":\"5001000000000\",\"stype_out_symbol\":\"ESZ6\"}");
        QCOMPARE(bar.kind, LiveEvent::Bar);
        QCOMPARE(bar.instrumentId, 42u);
        QCOMPARE(bar.close, 5001.0);
        QCOMPARE(bar.symbol, QString("ESZ6"));
        const LiveEvent mapping = parseLiveLine("{\"instrument_id\":42,\"stype_in_symbol\":\"ES.FUT\",\"stype_out_symbol\":\"ESZ6\"}");
        QCOMPARE(mapping.kind, LiveEvent::Mapping);
        QCOMPARE(mapping.pair, QString("ES.FUT"));
    }

    void liveGatewayFeedsOneBar()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        struct Script {
            int stage = 0;
            QByteArray buffer;
        };
        auto *script = new Script;
        connect(&server, &QTcpServer::newConnection, &server, [&server, script] {
            QTcpSocket *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [socket, script] {
                script->buffer += socket->readAll();
                if (script->stage == 0 && script->buffer.contains('\n')) {
                    const QByteArray auth = cramResponse("challenge", "1234567890abcdef1234567890abcdef");
                    if (!script->buffer.contains(auth) || !script->buffer.contains("dataset=GLBX.MDP3") || !script->buffer.contains("encoding=json")) {
                        script->stage = -1;
                        socket->write("success=0|error=bad\n");
                        return;
                    }
                    script->stage = 1;
                    socket->write("success=1|session_id=1\n");
                }
                if (script->stage == 1 && script->buffer.contains("start_session")) {
                    script->stage = 2;
                    socket->write("{\"rtype\":22,\"instrument_id\":42,\"stype_in_symbol\":\"ES.FUT\",\"stype_out_symbol\":\"ESZ6\"}\n");
                    socket->write("{\"rtype\":33,\"instrument_id\":42,\"ts_event\":\"1700000000000000000\",\"close\":\"5001000000000\"}\n");
                }
            });
            socket->write("lsg_version=test\ncram=challenge\n");
        });

        LiveWorker worker;
        LiveWorker::Job job;
        job.dataset = "GLBX.MDP3";
        job.symbols = {"ESZ6"};
        job.schema = "ohlcv-1m";
        job.startNs = 1700000000000000000LL;
        job.budgetMs = 2000;
        job.key = "1234567890abcdef1234567890abcdef";
        job.host = "127.0.0.1";
        job.port = server.serverPort();
        QSignalSpy done(&worker, &LiveWorker::stepFinished);
        worker.post(job);
        QVERIFY2(done.wait(6000), script->buffer.constData());
        bool found = false;
        for (const Tick &tick : worker.takeTicks())
            found = found || (tick.symbol == "ESZ6" && qAbs(tick.close - 5001.0) < 0.001);
        QVERIFY2(found, script->buffer.constData());
        QCOMPARE(script->stage, 2);
        QVERIFY(worker.heard().join(' ').contains("ESZ6"));
        delete script;
    }

    void sampleStepFindsLongAndShort()
    {
        QTemporaryDir dir;
        Backend backend(launch(dir.path()));
        backend.primaryAction();
        QVERIFY(backend.status().isEmpty());
        QVERIFY(backend.note().contains("DATABENTO_API_KEY"));
        QCOMPARE(backend.feedId(), QString("sample"));
        QCOMPARE(backend.signalCount(), 11);
        QCOMPARE(backend.seen(), 12);
        QCOMPARE(backend.classes().size(), 4);
        const auto classOf = [&backend](const QString &id) {
            for (const QVariant &value : backend.classes()) {
                const QVariantMap map = value.toMap();
                if (map.value("id").toString() == id)
                    return map;
            }
            return QVariantMap{};
        };
        const QVariantMap forexClass = classOf("Forex");
        QCOMPARE(forexClass.value("longs").toInt(), 2);
        QCOMPARE(forexClass.value("shorts").toInt(), 2);
        QCOMPARE(forexClass.value("direction").toString(), QString("Flat"));
        QCOMPARE(forexClass.value("lead").toString(), QString("6AZ6"));
        QCOMPARE(forexClass.value("home").toString(), QString("https://www.cmegroup.com/markets/fx.html"));
        const QVariantList forexSources = forexClass.value("sources").toList();
        QCOMPARE(forexSources.size(), 4);
        bool sawAussie = false;
        for (const QVariant &source : forexSources) {
            const QVariantMap map = source.toMap();
            if (map.value("symbol").toString() == QLatin1String("6AZ6")) {
                QVERIFY(map.value("url").toString().contains(QStringLiteral("australian-dollar")));
                sawAussie = true;
            }
        }
        QVERIFY(sawAussie);
        QVERIFY(forexClass.value("articlesDown").toBool());
        QCOMPARE(forexClass.value("reading").toList().size(), 0);
        QCOMPARE(sourceUrlFor("Stock", "MSFT", "MSFT"), QString("https://www.nasdaq.com/market-activity/stocks/msft"));
        QVERIFY(sourceUrlFor("Future", "ZZ.FUT", "ZZZ6").isEmpty());
        const QVariantMap futureClass = classOf("Future");
        QCOMPARE(futureClass.value("longs").toInt(), 2);
        QCOMPARE(futureClass.value("shorts").toInt(), 2);
        QCOMPARE(futureClass.value("direction").toString(), QString("Flat"));
        QVERIFY(futureClass.value("lead").toString() == "CLZ6" || futureClass.value("lead").toString() == "GCZ6");
        const QVariantMap stockClass = classOf("Stock");
        QCOMPARE(stockClass.value("longs").toInt(), 3);
        QCOMPARE(stockClass.value("shorts").toInt(), 0);
        QCOMPARE(stockClass.value("direction").toString(), QString("Long"));
        QCOMPARE(stockClass.value("lead").toString(), QString("MSFT"));
        QCOMPARE(classOf("Dex").value("direction").toString(), QString("Quiet"));
        QCOMPARE(backend.longCount(), 7);
        QCOMPARE(backend.shortCount(), 4);
        QVERIFY(backend.longNotional() > 0);
        QVERIFY(backend.shortNotional() > 0);
        QCOMPARE(backend.quiet(), QString("AAPL"));
        QCOMPARE(backend.holdText(), QString("16h"));
        QCOMPARE(backend.horizonText(), QString("2d"));
        QCOMPARE(backend.rows().first().toMap().value("relative").toDouble(), 1.0);
        QStringList sides;
        for (const QVariant &row : backend.rows()) {
            const QVariantMap map = row.toMap();
            sides << map.value("symbol").toString() + " " + map.value("side").toString();
            QCOMPARE(map.value("horizon").toString(), QString("2d"));
            QCOMPARE(map.value("length").toString(), QString("16h"));
            QVERIFY(map.value("units").toDouble() > 0);
            QVERIFY(map.value("whenMs").toDouble() > 0);
        }
        QVERIFY(sides.contains("ESZ6 Long"));
        QVERIFY(sides.contains("NQZ6 Long"));
        QVERIFY(sides.contains("CLZ6 Short"));
        QVERIFY(sides.contains("GCZ6 Short"));
        QVERIFY(sides.contains("MSFT Long"));
        QVERIFY(sides.contains("QQQ Long"));
        QVERIFY(sides.contains("SPY Long"));
        QVERIFY(sides.contains("6EZ6 Long"));
        QVERIFY(sides.contains("6BZ6 Long"));
        QVERIFY(sides.contains("6AZ6 Short"));
        QVERIFY(sides.contains("6JZ6 Short"));
        QVERIFY(!sides.contains("AAPL Long"));
        bool sawEs = false;
        for (const QVariant &row : backend.rows()) {
            const QVariantMap map = row.toMap();
            if (map.value("symbol").toString() != "ESZ6")
                continue;
            sawEs = true;
            QCOMPARE(map.value("venue").toString(), QString("CME Globex"));
            QCOMPARE(map.value("platform").toString(), QString("Futures account"));
            QCOMPARE(map.value("product").toString(), QString("E-mini S&P 500"));
            QCOMPARE(map.value("session").toString(), QString("Globex, nearly 23h"));
        }
        QVERIFY(sawEs);

        backend.setAsset("Forex");
        QCOMPARE(backend.signalCount(), 4);
        QCOMPARE(backend.longCount(), 2);
        QCOMPARE(backend.shortCount(), 2);
        QCOMPARE(backend.quiet(), QString());
        bool sawEuro = false;
        for (const QVariant &row : backend.rows()) {
            const QVariantMap map = row.toMap();
            QCOMPARE(map.value("asset").toString(), QString("Forex"));
            if (map.value("symbol").toString() != "6EZ6")
                continue;
            sawEuro = true;
            QCOMPARE(map.value("product").toString(), QString("EUR/USD futures"));
            QCOMPARE(map.value("venue").toString(), QString("CME Globex"));
        }
        QVERIFY(sawEuro);
        backend.setAsset("");
        QCOMPARE(backend.signalCount(), 11);
        backend.setAsset("Dex");
        QCOMPARE(backend.assetId(), QString("Dex"));
        QCOMPARE(backend.signalCount(), 0);
        QCOMPARE(backend.longCount(), 0);
        QCOMPARE(backend.shortCount(), 0);
        QCOMPARE(backend.quiet(), QString());
        backend.setAsset("");
        QCOMPARE(backend.signalCount(), 11);

        backend.setFilter("Short");
        QCOMPARE(backend.signalCount(), 4);
        QStringList shorts;
        for (const QVariant &row : backend.rows())
            shorts << row.toMap().value("symbol").toString();
        QVERIFY(shorts.contains("CLZ6"));
        QVERIFY(shorts.contains("GCZ6"));
        QVERIFY(shorts.contains("6AZ6"));
        QVERIFY(shorts.contains("6JZ6"));
        backend.setFilter("All");
        backend.nextMarket();
        QCOMPARE(backend.market(), QString("GLBX.MDP3"));
        QCOMPARE(backend.signalCount(), 8);
        QCOMPARE(backend.longCount(), 4);
        QCOMPARE(backend.shortCount(), 4);
        QCOMPARE(backend.quiet(), QString());

        const QJsonObject object = QJsonDocument::fromJson(backend.toJson()).object();
        QCOMPARE(object.value("desk").toString(), QString("keystone"));
        QCOMPARE(object.value("signals").toArray().size(), 11);
        QCOMPARE(object.value("strategy").toString(), QString("drift-tstat-v1"));
        QCOMPARE(object.value("schema").toString(), QString("ohlcv-1h"));
        QCOMPARE(object.value("scanMarkets").toArray().size(), 3);
        QCOMPARE(object.value("config").toObject().value("horizonBars").toInt(), 48);
        QCOMPARE(object.value("config").toObject().value("holdBars").toInt(), 16);

        Backend loaded(launch(dir.path(), true));
        QCOMPARE(loaded.signalCount(), 11);
        QVERIFY(loaded.status().isEmpty());
    }

    void liveWindowDoesNotInventPrices()
    {
        if (!qEnvironmentVariableIsEmpty("DATABENTO_API_KEY"))
            QSKIP("A Databento key is set, so this process would open the live gateway.");
        QTemporaryDir dir;
        Backend::Launch opened;
        opened.stateDir = dir.path();
        opened.deskPath = dir.path() + "/desk.json";
        opened.network = true;
        Backend backend(opened);
        backend.primaryAction();
        QCOMPARE(backend.signalCount(), 0);
        QCOMPARE(backend.feedId(), QString("dexscreener"));
        QVERIFY(backend.note().contains("DATABENTO_API_KEY"));
        QVERIFY(!backend.note().contains("Sample tape"));
        for (const QVariant &row : backend.rows()) {
            const QString symbol = row.toMap().value("symbol").toString();
            QVERIFY(symbol != QLatin1String("ESZ6"));
            QVERIFY(symbol != QLatin1String("CLZ6"));
            QVERIFY(symbol != QLatin1String("AAPL"));
        }
    }

    void dexSnapshotIsAPercentNotATstat()
    {
        const QDateTime now = QDateTime::fromMSecsSinceEpoch(1'700'000'000'000, QTimeZone::UTC);
        // The pair page is substituted below. A raw string that contains // makes moc drop the class.
        const QByteArray pairs = QByteArray(R"([
            {"chainId":"solana","dexId":"raydium","baseToken":{"address":"bonk","symbol":"BONK"},"quoteToken":{"symbol":"SOL"},"priceUsd":"0.000021","priceChange":{"h1":3.5,"h6":12.5,"h24":-4},"volume":{"h24":1500000},"liquidity":{"usd":250000},"url":"PAIRPAGE"},
            {"chainId":"solana","dexId":"meteora","baseToken":{"address":"bonk","symbol":"BONK"},"quoteToken":{"symbol":"USDC"},"priceUsd":"0.000021","priceChange":{"h6":50},"volume":{"h24":100},"liquidity":{"usd":12000}},
            {"chainId":"ethereum","dexId":"uniswap","baseToken":{"address":"pepe","symbol":"PEPE"},"quoteToken":{"symbol":"WETH"},"priceUsd":"0.0000091","priceChange":{"h6":-8,"h24":20},"volume":{"h24":800000},"liquidity":{"usd":900000}},
            {"chainId":"bsc","dexId":"pancakeswap","baseToken":{"address":"cake","symbol":"CAKE"},"quoteToken":{"symbol":"USDT"},"priceUsd":"2.5","priceChange":{"h6":-3},"volume":{"h24":40000},"liquidity":{"usd":80000}},
            {"chainId":"base","dexId":"aerodrome","baseToken":{"address":"dust","symbol":"DUST"},"quoteToken":{"symbol":"USDC"},"priceUsd":"1.2","priceChange":{"h6":40},"volume":{"h24":10},"liquidity":{"usd":100}},
            {"chainId":"solana","dexId":"orca","baseToken":{"address":"flat","symbol":"FLAT"},"quoteToken":{"symbol":"USDC"},"priceUsd":"1","priceChange":{"h1":5},"liquidity":{"usd":500000}},
            {"chainId":"solana","dexId":"raydium","baseToken":{"address":"wiggle","symbol":"WIGGLE"},"quoteToken":{"symbol":"USDC"},"priceUsd":"1","priceChange":{"h6":0.4},"liquidity":{"usd":500000},"volume":{"h24":500000}}
        ])").replace("PAIRPAGE", "https://dexscreener.com/solana/bonkpair");
        const QVector<Signal> rows = parseDexPairs(pairs, now);
        QCOMPARE(rows.size(), 3);
        QCOMPARE(rows.at(0).symbol, QString("BONK"));
        QCOMPARE(rows.at(0).sourceUrl, QString("https://dexscreener.com/solana/bonkpair"));
        QCOMPARE(rows.at(0).side, QString("Long"));
        QCOMPARE(rows.at(0).strength, 12.5);
        QCOMPARE(rows.at(0).asset, QString("Dex"));
        QCOMPARE(rows.at(0).market, QString("solana"));
        QCOMPARE(rows.at(0).venue, QString("Solana"));
        QCOMPARE(rows.at(0).access, QString("Raydium"));
        QCOMPARE(rows.at(0).product, QString("BONK/SOL"));
        QCOMPARE(rows.at(0).session, QString("6h move"));
        QCOMPARE(rows.at(0).horizon, QString("6h"));
        QCOMPARE(rows.at(0).length, QString("6h"));
        QVERIFY(qFuzzyIsNull(rows.at(0).units));
        QVERIFY(qFuzzyIsNull(rows.at(0).notional));
        QVERIFY(rows.at(0).snapshot);
        QCOMPARE(rows.at(0).liquidityUsd, 250000.0);
        QCOMPARE(rows.at(0).volumeUsd, 1500000.0);
        QVERIFY(rows.at(0).hourKnown);
        QCOMPARE(rows.at(0).hourChange, 3.5);
        QVERIFY(rows.at(0).dayKnown);
        QCOMPARE(rows.at(0).dayChange, -4.0);
        QVERIFY(qAbs(rows.at(0).price - 0.000021) < 1e-12);
        QCOMPARE(rows.at(1).symbol, QString("PEPE"));
        QCOMPARE(rows.at(1).side, QString("Short"));
        QCOMPARE(rows.at(1).strength, 8.0);
        QCOMPARE(rows.at(1).venue, QString("Ethereum"));
        QCOMPARE(rows.at(1).access, QString("Uniswap"));
        QVERIFY(!rows.at(1).hourKnown);
        QCOMPARE(rows.at(2).symbol, QString("CAKE"));
        QCOMPARE(rows.at(2).side, QString("Short"));
        QCOMPARE(rows.at(2).venue, QString("BNB Chain"));
        QCOMPARE(rows.at(2).access, QString("PancakeSwap"));

        const QByteArray wrapped = "{\"pairs\":" + pairs + "}";
        QCOMPARE(parseDexPairs(wrapped, now).size(), 3);
        QCOMPARE(parseDexPairs("{", now).size(), 0);

        const QByteArray pump = R"([{"chainId":"solana","dexId":"pumpswap","baseToken":{"address":"a","symbol":"AAA"},"quoteToken":{"symbol":"SOL"},"priceUsd":"1","priceChange":{"h6":2},"liquidity":{"usd":20000},"volume":{"h24":20000}}])";
        const QVector<Signal> pumped = parseDexPairs(pump, now);
        QCOMPARE(pumped.size(), 1);
        QCOMPARE(pumped.at(0).access, QString("PumpSwap"));

        QJsonArray many;
        for (int i = 0; i < 8; ++i) {
            many.append(QJsonObject{
                {"chainId", "solana"},
                {"dexId", "raydium"},
                {"baseToken", QJsonObject{{"address", QString("t%1").arg(i)}, {"symbol", QString("T%1").arg(i)}}},
                {"quoteToken", QJsonObject{{"symbol", "SOL"}}},
                {"priceUsd", "1"},
                {"priceChange", QJsonObject{{"h6", 10.0 + i}}},
                {"liquidity", QJsonObject{{"usd", 20000}}},
                {"volume", QJsonObject{{"h24", 20000}}},
            });
        }
        const QVector<Signal> capped = parseDexPairs(QJsonDocument(many).toJson(QJsonDocument::Compact), now);
        QCOMPARE(capped.size(), 6);
        QCOMPARE(capped.at(0).symbol, QString("T7"));
        QCOMPARE(capped.at(0).strength, 17.0);

        const QByteArray saved = encodeSignals(rows, "sample", QString(), 0, QString());
        QVector<Signal> decoded;
        QVERIFY(decodeSignals(saved, &decoded, nullptr, nullptr, nullptr));
        QCOMPARE(decoded.size(), 3);
        QVERIFY(decoded.at(0).snapshot);
        QCOMPARE(decoded.at(0).asset, QString("Dex"));
        QCOMPARE(decoded.at(0).strength, 12.5);
        QCOMPARE(decoded.at(0).liquidityUsd, 250000.0);
    }

    void dexRequestsStayOnTheBusiestChains()
    {
        const QByteArray boosts = R"([
            {"chainId":"Solana","tokenAddress":"AAA"},
            {"chainId":"solana","tokenAddress":"AAA"},
            {"chainId":"ethereum","tokenAddress":"BBB"},
            {"chainId":"base","tokenAddress":""},
            {"tokenAddress":"CCC"},
            {"chainId":"bsc","tokenAddress":"DD,EE"}
        ])";
        const QVector<DexToken> tokens = dexTokens(boosts);
        QCOMPARE(tokens.size(), 2);
        QCOMPARE(tokens.at(0).chain, QString("solana"));
        QCOMPARE(tokens.at(0).address, QString("AAA"));
        QCOMPARE(tokens.at(1).chain, QString("ethereum"));

        QVector<DexToken> crowded;
        for (int i = 0; i < 3; ++i)
            crowded.append(DexToken{"solana", QString("S%1").arg(i)});
        for (int i = 0; i < 2; ++i)
            crowded.append(DexToken{"ethereum", QString("E%1").arg(i)});
        crowded.append(DexToken{"base", "B0"});
        crowded.append(DexToken{"arbitrum", "A0"});
        crowded.append(DexToken{"optimism", "O0"});
        const QVector<DexBatch> batches = dexBatches(crowded, 2, 2);
        QCOMPARE(batches.size(), 2);
        QCOMPARE(batches.at(0).chain, QString("solana"));
        QCOMPARE(batches.at(0).addresses, QStringList({"S0", "S1"}));
        QCOMPARE(batches.at(1).chain, QString("ethereum"));
        QCOMPARE(batches.at(1).addresses, QStringList({"E0", "E1"}));

        const QVector<DexBatch> tie = dexBatches({DexToken{"solana", "a"}, DexToken{"ethereum", "b"}}, 1, 5);
        QCOMPARE(tie.size(), 1);
        QCOMPARE(tie.at(0).chain, QString("ethereum"));
    }

    void missingDeskIsAnErrorOnShow()
    {
        QTemporaryDir dir;
        Backend backend(launch(dir.path(), true));
        QVERIFY(backend.status().contains("No signals"));
        QCOMPARE(backend.signalCount(), 0);
    }

    void brokenDeskIsAnError()
    {
        QTemporaryDir dir;
        write(dir.filePath("signals.json"), "{");
        Backend backend(launch(dir.path()));
        QVERIFY(backend.status().contains("not a Keystone desk"));
    }

    void themeFallsBack()
    {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QString("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QString("black"));
    }

    void themeReadsAccent()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("theme");
        write(dir.path() + "/theme/colors.toml", "accent = \"#112233\"\n");

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QString("#112233"));
        QCOMPARE(theme.accentForeground(), QString("white"));
    }

    void themeFollowsHyprlandRounding()
    {
        QTemporaryDir dir;
        const QString response = dir.filePath("response.json"), command = dir.filePath("hyprctl");
        write(command, "#!/bin/sh\ncat '" + response.toUtf8() + "'\n");
        QVERIFY(QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        write(response, "{\"int\":0}");

        Theme theme(dir.path(), nullptr, command);
        QCOMPARE(theme.radius(), 0);
        QVERIFY(write(response, "{\"int\":6}"));
        QTRY_COMPARE(theme.radius(), 6);
    }

    void translatorFallsBackToEnglish()
    {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Side").isNull());
    }

    void translatorFollowsTheLanguageFile()
    {
        QTemporaryDir dir;
        write(dir.path() + "/language", "da\n");
        write(dir.path() + "/da.json", R"({"Side": "Sidefelt", "Long": "Lang"})");

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("da"));
        QCOMPARE(translator.translate("Main", "Long"), QString("Lang"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void h6MonthChangesAddToM2()
    {
        const QVector<double> m2 = ramp(1000, 10, 14);
        const QVector<double> currency = ramp(100, 1, 14);
        const QVector<double> demand = ramp(200, 2, 14);
        const QVector<double> liquid = ramp(300, 4, 14);
        const QVector<double> smallTime = ramp(400, 5, 14);
        const QVector<double> funds = ramp(500, -2, 14);
        const QByteArray xml = "<Data>" + h6Series("M2.M", ramp(1, 1, 2))
            + h6Series("M2.M", m2)
            + h6Series("M2.M", ramp(9000, 1, 14), "129", "NSA")
            + h6Series("MCU.M", currency)
            + h6Series("MCU.M", ramp(1, 1, 14), "17", "SA")
            + h6Series("MDD.M", demand)
            + h6Series("MDL.M", liquid)
            + h6Series("MDTS.M", smallTime)
            + h6Series("MMFGB.M", funds) + "</Data>";

        const MoneyRead read = parseH6(xml);
        QVERIFY(read.ok);
        QCOMPARE(read.asOf, QString("2025-02-28"));
        QCOMPARE(read.level, 1130.0);
        QCOMPARE(read.month, 10.0);
        QVERIFY(read.yearKnown);
        QCOMPARE(read.year, 120.0);
        QCOMPARE(read.parts.size(), 5);
        QCOMPARE(read.parts.at(0).id, QString("MCU.M"));
        QCOMPARE(read.parts.at(0).billions, 113.0);
        QCOMPARE(read.parts.at(0).month, 1.0);
        QCOMPARE(read.parts.at(1).month, 2.0);
        QCOMPARE(read.parts.at(2).month, 4.0);
        QCOMPARE(read.parts.at(3).month, 5.0);
        QCOMPARE(read.parts.at(4).id, QString("MMFGB.M"));
        QCOMPARE(read.parts.at(4).month, -2.0);
        double sum = 0;
        for (const MoneyPart &part : read.parts) {
            QVERIFY(part.yearKnown);
            sum += part.month;
        }
        QCOMPARE(sum, read.month);

        const MoneyRead thin = parseH6("<Data>" + h6Series("M2.M", ramp(50, 5, 2)) + h6Series("MCU.M", ramp(10, 2, 2)) + "</Data>");
        QVERIFY(thin.ok);
        QCOMPARE(thin.month, 5.0);
        QVERIFY(!thin.yearKnown);
        QCOMPARE(thin.parts.size(), 1);
        QVERIFY(!thin.parts.at(0).yearKnown);
        QVERIFY(!parseH6(QByteArray()).ok);
        QVERIFY(!parseH6(h6Series("M2.M", ramp(1, 1, 1))).ok);

        bool ok = false;
        const QByteArray stored = zipLocal("notes.txt", "skip", "skip", 0) + zipLocal("H6_data.xml", xml, xml, 0);
        QCOMPARE(unzipH6(stored, &ok), xml);
        QVERIFY(ok);
        const QByteArray deflated = deflateRaw(xml);
        QVERIFY(!deflated.isEmpty());
        ok = false;
        QCOMPARE(unzipH6(zipLocal("H6_data.xml", xml, deflated, 8), &ok), xml);
        QVERIFY(ok);
        QByteArray described = stored;
        described[6] = char(uchar(described[6]) | 0x08);
        ok = true;
        QVERIFY(unzipH6(described, &ok).isEmpty());
        QVERIFY(!ok);
        ok = true;
        QVERIFY(unzipH6(zipLocal("other.xml", xml, xml, 0), &ok).isEmpty());
        QVERIFY(!ok);
    }

    void translatorPicksPluralForms()
    {
        QTemporaryDir dir;
        write(dir.path() + "/language", "da\n");
        write(dir.path() + "/en.json", R"({"%n signals": {"one": "%n signal", "other": "%n signals"}})");
        write(dir.path() + "/da.json", R"({"%n signals": {"one": "%n signal", "other": "%n signaler"}})");

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n signals", nullptr, 1), QString("%n signal"));
        QCOMPARE(translator.translate("Main", "%n signals", nullptr, 2), QString("%n signaler"));
    }

    void parseFeedKeepsHttpsAndCapsAtFour()
    {
        const QByteArray rss =
            "<?xml version=\"1.0\"?><rss><channel>"
            "<item><title>  Euro FX futures fell  </title><link>https://news.example/euro</link></item>"
            "<item><title>Plain http</title><link>http://news.example/plain</link></item>"
            "<item><title></title><link>https://news.example/empty</link></item>"
            "<item><title>javascript</title><link>javascript:alert(1)</link></item>"
            "<item><title>Gold</title><link>https://news.example/gold</link></item>"
            "<item><title>Gold again</title><link>https://news.example/gold</link></item>"
            "<item><title>Crude</title><link>https://news.example/crude</link></item>"
            "<item><title>Stocks</title><link>https://news.example/stocks</link></item>"
            "<item><title>Fifth is past the cap</title><link>https://news.example/fifth</link></item>"
            "</channel></rss>";
        const QVector<Article> fromRss = parseFeed(rss);
        QCOMPARE(fromRss.size(), 4);
        QCOMPARE(fromRss.at(0).title, QString("Euro FX futures fell"));
        QCOMPARE(fromRss.at(0).url, QString("https://news.example/euro"));
        QCOMPARE(fromRss.at(1).url, QString("https://news.example/gold"));
        QCOMPARE(fromRss.at(3).url, QString("https://news.example/stocks"));

        const QByteArray atom =
            "<feed xmlns=\"http://www.w3.org/2005/Atom\">"
            "<entry><title>Dex pools</title>"
            "<link href=\"https://news.example/dex\" rel=\"alternate\"/>"
            "</entry></feed>";
        const QVector<Article> fromAtom = parseFeed(atom);
        QCOMPARE(fromAtom.size(), 1);
        QCOMPARE(fromAtom.at(0).title, QString("Dex pools"));
        QCOMPARE(fromAtom.at(0).url, QString("https://news.example/dex"));
        QVERIFY(parseFeed(QByteArray()).isEmpty());
    }

    void parseNasdaqDollarVolumeKeepsTheirOrder()
    {
        const QByteArray body =
            "{\"data\":{\"STOCKS\":{"
            "\"MostAdvanced\":{\"table\":{\"headers\":{\"lastSalePrice\":\"Last\",\"change\":\"% Change\"},"
            "\"rows\":[{\"symbol\":\"BBCIW\",\"lastSalePrice\":\"$0.0598\",\"lastSaleChange\":\"+0.0398\",\"change\":\"+199%\"}]}},"
            "\"MostActiveByDollarVolume\":{\"dataAsOf\":\"Data as of Nov 27, 2026 4:15 PM ET\","
            "\"table\":{\"headers\":{\"lastSalePrice\":\"Last\",\"change\":\"% Change\"},\"rows\":["
            "{\"symbol\":\"NVDA\",\"lastSalePrice\":\"$150.49\",\"lastSaleChange\":\"+1.19\",\"change\":\"+0.7971%\"},"
            "{\"symbol\":\"BRK/B\",\"lastSalePrice\":\"$500.00\",\"lastSaleChange\":\"+1.00\",\"change\":\"+1%\"},"
            "{\"symbol\":\"SPY\",\"lastSalePrice\":\"N/A\",\"lastSaleChange\":\"0\",\"change\":\"0%\"},"
            "{\"symbol\":\"QQQ\",\"lastSalePrice\":\"$650.99\",\"lastSaleChange\":\"+17.06\",\"change\":\"+2.6911%\"},"
            "{\"symbol\":\"MU\",\"lastSalePrice\":\"$646.95\",\"lastSaleChange\":\"+45.7\",\"change\":\"+7.6008%\"},"
            "{\"symbol\":\"AAPL\",\"lastSalePrice\":\"$358.54\",\"lastSaleChange\":\"+2.96\",\"change\":\"+0.83%\"},"
            "{\"symbol\":\"TSLA\",\"lastSalePrice\":\"$400.00\",\"lastSaleChange\":\"+4.00\",\"change\":\"+1%\"},"
            "{\"symbol\":\"MSFT\",\"lastSalePrice\":\"$1.00\",\"lastSaleChange\":\"0\",\"change\":\"flat\"}"
            "]}}}}}";
        const NasdaqBoard board = parseNasdaqDollarVolume(body);
        QCOMPARE(board.rows.size(), 4);
        QCOMPARE(board.asOf, QString("Data as of Nov 27, 2026 4:15 PM ET"));
        QCOMPARE(board.rows.at(0).title, QString("NVDA $150.49 +1.19 +0.7971%"));
        QCOMPARE(board.rows.at(0).url, QString("https://www.nasdaq.com/market-activity/stocks/nvda"));
        QCOMPARE(board.rows.at(1).title, QString("QQQ $650.99 +17.06 +2.6911%"));
        QCOMPARE(board.rows.at(2).title, QString("MU $646.95 +45.7 +7.6008%"));
        QCOMPARE(board.rows.at(3).title, QString("AAPL $358.54 +2.96 +0.83%"));

        const QByteArray shareVolume =
            "{\"data\":{\"STOCKS\":{\"MostActiveByDollarVolume\":{\"dataAsOf\":\"later\","
            "\"table\":{\"headers\":{\"lastSalePrice\":\"Last\",\"change\":\"Share Volume\"},"
            "\"rows\":[{\"symbol\":\"NVDA\",\"lastSalePrice\":\"$150.49\",\"lastSaleChange\":\"+1.19\",\"change\":\"+0.7971%\"}]}}}}}";
        QVERIFY(parseNasdaqDollarVolume(shareVolume).rows.isEmpty());
        QVERIFY(parseNasdaqDollarVolume(shareVolume).asOf.isEmpty());
        QVERIFY(parseNasdaqDollarVolume(QByteArray()).rows.isEmpty());
    }

private:
    static Backend::Launch launch(const QString &directory, bool requireBook = false)
    {
        Backend::Launch launch;
        launch.stateDir = directory;
        launch.deskPath = directory + "/desk.json";
        launch.requireBook = requireBook;
        return launch;
    }

    static Series series(const QString &market, const QString &pair, const QString &symbol, double first, double growth)
    {
        Series row;
        row.market = market;
        row.pair = pair;
        row.symbol = symbol;
        const qint64 start = 1764144000000000000LL;
        const qint64 step = qint64(schemaSeconds(Desk().schema)) * 1000000000LL;
        for (int i = 0; i < 49; ++i) {
            Bar bar;
            bar.tsNs = start + i * step;
            const double tapeNoise = 0.0002 * std::sin(i * 1.37);
            bar.close = first * std::pow(growth, i) * (1.0 + tapeNoise);
            row.bars.append(bar);
        }
        return row;
    }

    static bool write(const QString &path, const QByteArray &contents)
    {
        QFile file(path);
        return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(contents) == contents.size();
    }

    static QVector<double> ramp(double start, double step, int count)
    {
        QVector<double> values;
        for (int i = 0; i < count; ++i)
            values.append(start + i * step);
        return values;
    }

    static QByteArray h6Series(const char *name, const QVector<double> &values, const char *freq = "129",
                               const char *adjusted = "SA")
    {
        QByteArray xml = QByteArray("<Series SERIES_NAME=\"") + name + "\" FREQ=\"" + freq + "\" ADJUSTED=\"" + adjusted + "\">";
        for (int i = 0; i < values.size(); ++i) {
            const int year = 2024 + (i / 12);
            const int month = (i % 12) + 1;
            xml += "<Obs OBS_VALUE=\"" + QByteArray::number(values.at(i), 'f', 1) + "\" TIME_PERIOD=\""
                + QByteArray::number(year) + "-" + QByteArray::number(month).rightJustified(2, '0') + "-28\"/>";
        }
        xml += "</Series>";
        return xml;
    }

    static void put16(QByteArray &out, int value)
    {
        out.append(char(value & 0xff));
        out.append(char((value >> 8) & 0xff));
    }

    static void put32(QByteArray &out, quint32 value)
    {
        out.append(char(value & 0xff));
        out.append(char((value >> 8) & 0xff));
        out.append(char((value >> 16) & 0xff));
        out.append(char((value >> 24) & 0xff));
    }

    static QByteArray zipLocal(const QByteArray &name, const QByteArray &raw, const QByteArray &stored, int method)
    {
        QByteArray out;
        put32(out, 0x04034b50u);
        put16(out, 20);
        put16(out, 0);
        put16(out, method);
        put16(out, 0);
        put16(out, 0);
        put32(out, quint32(::crc32(0, reinterpret_cast<const Bytef *>(raw.constData()), uInt(raw.size()))));
        put32(out, quint32(stored.size()));
        put32(out, quint32(raw.size()));
        put16(out, name.size());
        put16(out, 0);
        out += name;
        out += stored;
        return out;
    }

    static QByteArray deflateRaw(const QByteArray &raw)
    {
        z_stream stream{};
        if (deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
            return {};
        QByteArray out(int(::compressBound(uLong(raw.size()))), Qt::Uninitialized);
        stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(raw.constData()));
        stream.avail_in = uInt(raw.size());
        stream.next_out = reinterpret_cast<Bytef *>(out.data());
        stream.avail_out = uInt(out.size());
        const int rc = deflate(&stream, Z_FINISH);
        const int produced = int(stream.total_out);
        deflateEnd(&stream);
        if (rc != Z_STREAM_END)
            return {};
        out.resize(produced);
        return out;
    }
};

QTEST_MAIN(KeystoneTests)
#include "keystone_tests.moc"

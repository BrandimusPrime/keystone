#include "dex.h"

#include <QEventLoop>
#include <QUrl>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSet>
#include <QTimer>
#include <algorithm>
#include <cmath>

namespace {

constexpr double kMinLiquidityUsd = 10000;
constexpr double kMinMovePercent = 1;
constexpr int kMaxPairs = 6;

bool finiteNumber(const QJsonValue &value, double *out) {
    if (value.isDouble())
        *out = value.toDouble();
    else if (value.isString()) {
        bool ok = false;
        *out = value.toString().toDouble(&ok);
        if (!ok)
            return false;
    } else {
        return false;
    }
    return std::isfinite(*out);
}

QString titled(const QString &id) {
    QStringList words;
    const QString spaced = QString(id).replace('_', ' ').replace('-', ' ');
    for (const QString &word : spaced.split(' ', Qt::SkipEmptyParts))
        words.append(word.size() <= 1 ? word.toUpper() : word.left(1).toUpper() + word.mid(1));
    return words.join(' ');
}

QString chainLabel(const QString &chain) {
    if (chain == QLatin1String("solana"))
        return QStringLiteral("Solana");
    if (chain == QLatin1String("ethereum"))
        return QStringLiteral("Ethereum");
    if (chain == QLatin1String("base"))
        return QStringLiteral("Base");
    if (chain == QLatin1String("bsc"))
        return QStringLiteral("BNB Chain");
    if (chain == QLatin1String("arbitrum"))
        return QStringLiteral("Arbitrum");
    if (chain == QLatin1String("polygon"))
        return QStringLiteral("Polygon");
    if (chain == QLatin1String("avalanche"))
        return QStringLiteral("Avalanche");
    if (chain == QLatin1String("optimism"))
        return QStringLiteral("Optimism");
    if (chain == QLatin1String("sui"))
        return QStringLiteral("Sui");
    if (chain == QLatin1String("ton"))
        return QStringLiteral("TON");
    if (chain == QLatin1String("tron"))
        return QStringLiteral("Tron");
    if (chain == QLatin1String("hyperliquid"))
        return QStringLiteral("Hyperliquid");
    if (chain == QLatin1String("zksync"))
        return QStringLiteral("zkSync");
    if (chain == QLatin1String("near"))
        return QStringLiteral("NEAR");
    return titled(chain);
}

QString dexLabel(const QString &dex) {
    if (dex == QLatin1String("uniswap"))
        return QStringLiteral("Uniswap");
    if (dex == QLatin1String("raydium"))
        return QStringLiteral("Raydium");
    if (dex == QLatin1String("pumpswap"))
        return QStringLiteral("PumpSwap");
    if (dex == QLatin1String("pumpfun"))
        return QStringLiteral("Pump.fun");
    if (dex == QLatin1String("meteora"))
        return QStringLiteral("Meteora");
    if (dex == QLatin1String("orca"))
        return QStringLiteral("Orca");
    if (dex == QLatin1String("pancakeswap"))
        return QStringLiteral("PancakeSwap");
    if (dex == QLatin1String("aerodrome"))
        return QStringLiteral("Aerodrome");
    if (dex == QLatin1String("sushiswap"))
        return QStringLiteral("SushiSwap");
    if (dex == QLatin1String("traderjoe"))
        return QStringLiteral("Trader Joe");
    if (dex == QLatin1String("camelot"))
        return QStringLiteral("Camelot");
    if (dex == QLatin1String("velodrome"))
        return QStringLiteral("Velodrome");
    if (dex == QLatin1String("quickswap"))
        return QStringLiteral("QuickSwap");
    if (dex == QLatin1String("pulsex"))
        return QStringLiteral("PulseX");
    if (dex == QLatin1String("curve"))
        return QStringLiteral("Curve");
    if (dex == QLatin1String("balancer"))
        return QStringLiteral("Balancer");
    return titled(dex);
}

bool safeChain(const QString &chain) {
    if (chain.isEmpty() || chain.size() > 32)
        return false;
    for (const QChar mark : chain) {
        if (!mark.isLetterOrNumber() && mark != QLatin1Char('-'))
            return false;
    }
    return true;
}

struct Candidate {
    Signal signal;
    double move = 0;
    double liquidity = 0;
};

} // namespace

QVector<DexToken> dexTokens(const QByteArray &json) {
    const QJsonDocument document = QJsonDocument::fromJson(json);
    const QJsonArray rows = document.isArray() ? document.array() : document.object().value("pairs").toArray();
    QVector<DexToken> tokens;
    QSet<QString> seen;
    for (const QJsonValue &value : rows) {
        const QJsonObject object = value.toObject();
        const QString chain = object.value("chainId").toString().trimmed().toLower();
        const QString address = object.value("tokenAddress").toString().trimmed();
        if (!safeChain(chain) || address.isEmpty() || address.contains(QLatin1Char(',')) || address.contains(QLatin1Char('/')))
            continue;
        const QString key = chain + QLatin1Char('\t') + address;
        if (seen.contains(key))
            continue;
        seen.insert(key);
        tokens.append(DexToken{chain, address});
    }
    return tokens;
}

QVector<DexBatch> dexBatches(const QVector<DexToken> &tokens, int maxChains, int maxAddresses) {
    QHash<QString, int> counts;
    for (const DexToken &token : tokens) {
        if (safeChain(token.chain) && !token.address.isEmpty())
            counts[token.chain] += 1;
    }
    QStringList chains = counts.keys();
    std::sort(chains.begin(), chains.end(), [&counts](const QString &a, const QString &b) {
        if (counts.value(a) != counts.value(b))
            return counts.value(a) > counts.value(b);
        return a < b;
    });
    if (maxChains > 0 && chains.size() > maxChains)
        chains = chains.mid(0, maxChains);
    const int cap = qMax(1, maxAddresses);
    QVector<DexBatch> batches;
    for (const QString &chain : chains) {
        DexBatch batch;
        batch.chain = chain;
        for (const DexToken &token : tokens) {
            if (token.chain != chain)
                continue;
            if (batch.addresses.size() >= cap)
                break;
            if (!batch.addresses.contains(token.address))
                batch.addresses.append(token.address);
        }
        if (!batch.addresses.isEmpty())
            batches.append(batch);
    }
    return batches;
}

QVector<Signal> parseDexPairs(const QByteArray &json, const QDateTime &now) {
    const QJsonDocument document = QJsonDocument::fromJson(json);
    QJsonArray rows;
    if (document.isArray())
        rows = document.array();
    else if (document.isObject())
        rows = document.object().value("pairs").toArray();
    const qint64 whenNs = (now.isValid() ? now : QDateTime::currentDateTimeUtc()).toMSecsSinceEpoch() * 1000000LL;
    QHash<QString, int> best;
    QVector<Candidate> kept;
    for (const QJsonValue &value : rows) {
        const QJsonObject object = value.toObject();
        const QString chain = object.value("chainId").toString().trimmed().toLower();
        const QString dex = object.value("dexId").toString().trimmed().toLower();
        const QJsonObject base = object.value("baseToken").toObject();
        const QJsonObject quote = object.value("quoteToken").toObject();
        QString symbol = base.value("symbol").toString().trimmed();
        const QString quoteSymbol = quote.value("symbol").toString().trimmed();
        const QString address = base.value("address").toString().trimmed();
        if (!safeChain(chain) || dex.isEmpty() || symbol.isEmpty())
            continue;
        if (symbol.size() > 32)
            symbol = symbol.left(32);
        double price = 0;
        if (!finiteNumber(object.value("priceUsd"), &price) || price <= 0)
            continue;
        const QJsonObject change = object.value("priceChange").toObject();
        double move = 0;
        if (!finiteNumber(change.value("h6"), &move) || std::abs(move) < kMinMovePercent)
            continue;
        double liquidity = 0;
        if (!finiteNumber(object.value("liquidity").toObject().value("usd"), &liquidity) || liquidity < kMinLiquidityUsd)
            continue;
        double volume = 0;
        finiteNumber(object.value("volume").toObject().value("h24"), &volume);
        double hour = 0;
        double day = 0;
        const bool hourKnown = finiteNumber(change.value("h1"), &hour);
        const bool dayKnown = finiteNumber(change.value("h24"), &day);

        Signal signal;
        signal.side = move > 0 ? QStringLiteral("Long") : QStringLiteral("Short");
        signal.market = chain;
        signal.symbol = symbol;
        signal.pair = quoteSymbol.isEmpty() ? symbol : symbol + QLatin1Char('/') + quoteSymbol;
        signal.price = price;
        signal.whenNs = whenNs;
        signal.lengthSeconds = 6 * 3600;
        signal.horizon = durationText(signal.lengthSeconds);
        signal.length = signal.horizon;
        signal.venue = chainLabel(chain);
        signal.access = dexLabel(dex);
        signal.product = signal.pair;
        signal.session = QStringLiteral("6h move");
        signal.asset = QStringLiteral("Dex");
        signal.strength = std::abs(move);
        signal.snapshot = true;
        signal.liquidityUsd = liquidity;
        signal.volumeUsd = std::isfinite(volume) && volume > 0 ? volume : 0;
        signal.hourChange = hour;
        signal.dayChange = day;
        signal.hourKnown = hourKnown;
        signal.dayKnown = dayKnown;
        const QUrl page(object.value(QLatin1String("url")).toString().trimmed());
        if (page.scheme() == QLatin1String("https") && page.host() == QLatin1String("dexscreener.com")
            && page.path().size() > 1) {
            signal.sourceUrl = page.toString();
        } else {
            const QString pairAddress = object.value(QLatin1String("pairAddress")).toString().trimmed();
            bool plain = pairAddress.size() >= 8 && pairAddress.size() <= 128;
            for (const QChar mark : pairAddress) {
                if (!mark.isLetterOrNumber())
                    plain = false;
            }
            if (plain)
                signal.sourceUrl = QStringLiteral("https://dexscreener.com/") + chain + QLatin1Char('/') + pairAddress;
        }

        const QString key = chain + QLatin1Char('\t') + (address.isEmpty() ? symbol : address);
        Candidate candidate{signal, std::abs(move), liquidity};
        const auto found = best.constFind(key);
        if (found == best.cend()) {
            best.insert(key, kept.size());
            kept.append(candidate);
            continue;
        }
        Candidate &have = kept[found.value()];
        if (candidate.liquidity > have.liquidity || (candidate.liquidity == have.liquidity && candidate.move > have.move))
            have = candidate;
    }
    std::sort(kept.begin(), kept.end(), [](const Candidate &a, const Candidate &b) {
        if (a.move != b.move)
            return a.move > b.move;
        if (a.liquidity != b.liquidity)
            return a.liquidity > b.liquidity;
        return a.signal.symbol < b.signal.symbol;
    });
    if (kept.size() > kMaxPairs)
        kept.resize(kMaxPairs);
    QVector<Signal> parsed;
    parsed.reserve(kept.size());
    for (const Candidate &candidate : kept)
        parsed.append(candidate.signal);
    return parsed;
}

QByteArray DexFetcher::get(const QUrl &url, bool *ok) {
    *ok = false;
    if (m_abort)
        return {};
    QNetworkAccessManager network;
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Keystone/1.0"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply *reply = network.get(request);
    QEventLoop loop;
    m_loop = &loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(8000);
    loop.exec();
    m_loop = nullptr;
    if (m_abort) {
        reply->abort();
        reply->deleteLater();
        return {};
    }
    const bool timedOut = !timer.isActive();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray body = reply->readAll();
    if (timedOut)
        reply->abort();
    reply->deleteLater();
    if (timedOut || status < 200 || status >= 300 || body.size() > 2000000)
        return {};
    *ok = true;
    return body;
}

void DexFetcher::fetch() {
    if (m_abort)
        return;
    QVector<DexToken> tokens;
    bool listed = false;
    bool ok = false;
    const QByteArray boosts = get(QUrl(QStringLiteral("https://api.dexscreener.com/token-boosts/top/v1")), &ok);
    if (ok) {
        tokens += dexTokens(boosts);
        listed = true;
    }
    if (m_abort)
        return;
    ok = false;
    const QByteArray profiles = get(QUrl(QStringLiteral("https://api.dexscreener.com/token-profiles/latest/v1")), &ok);
    if (ok) {
        tokens += dexTokens(profiles);
        listed = true;
    }
    if (!listed || m_abort) {
        if (!m_abort)
            emit ready(QByteArray(), false);
        return;
    }
    QJsonArray pairs;
    bool any = false;
    const QVector<DexBatch> batches = dexBatches(tokens, 4, 30);
    for (const DexBatch &batch : batches) {
        if (m_abort)
            return;
        const QUrl url(QStringLiteral("https://api.dexscreener.com/tokens/v1/%1/%2").arg(batch.chain, batch.addresses.join(QLatin1Char(','))));
        ok = false;
        const QByteArray body = get(url, &ok);
        if (!ok)
            continue;
        any = true;
        const QJsonDocument document = QJsonDocument::fromJson(body);
        const QJsonArray rows = document.isArray() ? document.array() : document.object().value("pairs").toArray();
        for (const QJsonValue &value : rows) {
            if (value.isObject())
                pairs.append(value);
        }
    }
    if (m_abort)
        return;
    if (!any) {
        emit ready(QByteArray(), false);
        return;
    }
    emit ready(QJsonDocument(pairs).toJson(QJsonDocument::Compact), true);
}

void DexFetcher::abort() {
    m_abort = true;
    if (m_loop)
        m_loop->quit();
}

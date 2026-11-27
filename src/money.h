#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QVector>

// One H.6 pocket. Billions of dollars, seasonally adjusted, from the
// Federal Reserve statistical release. A month figure is this observation
// minus the previous one. It is not a flow into a traded market.
struct MoneyPart {
    QString id;
    double billions = 0;
    double month = 0;
    double year = 0;
    bool yearKnown = false;
};

struct MoneyRead {
    bool ok = false;
    QString asOf;
    double level = 0;
    double month = 0;
    double year = 0;
    bool yearKnown = false;
    QVector<MoneyPart> parts;
};

// H6_data.xml from the Board's H.6 zip. Unknown series are ignored.
MoneyRead parseH6(const QByteArray &xml);

// The XML entry inside the official zip. Other entries are left alone.
QByteArray unzipH6(const QByteArray &zip, bool *ok);

// Downloads the H.6 zip on a worker thread. abort() stops the request.
class MoneyFetcher : public QObject {
    Q_OBJECT

public slots:
    void fetch();
    void abort();

signals:
    void ready(QByteArray json, bool ok);

private:
    class QEventLoop *m_loop = nullptr;
    bool m_abort = false;
};

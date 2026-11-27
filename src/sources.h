#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QVector>

// One line from a venue. It is their figure and their link, not a signal.
struct Article {
    QString title;
    QString url;
};

// Nasdaq's dollar-volume board. The rows stay in Nasdaq's order.
// A last sale here is not a side.
struct NasdaqBoard {
    QString asOf;
    QVector<Article> rows;
};

// RSS or Atom. Only https links are kept, and only the first four.
QVector<Article> parseFeed(const QByteArray &xml);

// Nasdaq market-movers JSON. Keeps the dollar-volume table only when its
// headers name the last sale and the percent. Other tables are ignored.
NasdaqBoard parseNasdaqDollarVolume(const QByteArray &json);

// The stock board, on a worker thread. abort() stops the request.
class SourceFetcher : public QObject {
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

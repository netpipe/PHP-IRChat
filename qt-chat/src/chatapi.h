// Talks to the PHP-IRChat HTTP API. All calls are blocking (with a timeout) so the UI code stays
// simple; each returns the parsed JSON object. Authentication uses the token from login().
#pragma once
#include <QObject>
#include <QString>
#include <QJsonObject>
#include <QNetworkAccessManager>

class ChatApi : public QObject {
    Q_OBJECT
public:
    explicit ChatApi(QObject *parent = nullptr);
    void setServer(const QString &url) { m_base = url; }
    QString server() const { return m_base; }
    QString nick() const { return m_nick; }
    bool loggedIn() const { return !m_token.isEmpty(); }

    // Each returns the JSON reply; check ["error"] for failures. post() is the raw call.
    QJsonObject post(const QString &action, const QJsonObject &params);
    bool login(const QString &nick, QString &err);
    void logout();
    QJsonObject state();
    QJsonObject messages(const QString &channel, qint64 since);
    QJsonObject channelTime(const QString &channel);
    QJsonObject users(const QString &channel);
    QJsonObject send(const QString &text);
    QJsonObject setActive(const QString &channel);
    QJsonObject setAway(bool away);

    QString lastError;
private:
    QNetworkAccessManager m_net;
    QString m_base, m_token, m_nick;
    int m_timeoutMs = 15000;
};

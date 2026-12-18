// Talks to the PHP-IRChat HTTP API. User actions use the blocking calls (with a timeout) so the UI
// code stays simple; the background refresh uses postAsync(). Each returns the parsed JSON object. Authentication uses the token from login().
#pragma once
#include <QObject>
#include <QString>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <functional>

class QNetworkReply;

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
    // Non-blocking version used by the background refresh: no nested event loop, the callback runs
    // when the reply arrives (or with {"error":...} on failure / timeout).
    using Callback = std::function<void(const QJsonObject &)>;
    void postAsync(const QString &action, const QJsonObject &params, Callback cb);
    // joinDefault = let the server put us in its default channel (#lobby unless changed there)
    bool login(const QString &nick, QString &err, bool joinDefault = true);
    // non-blocking login (auto-reconnect); keeps the old token until the new one arrives
    void loginAsync(const QString &nick, std::function<void(bool ok, const QString &err)> cb, bool joinDefault = true);
    void logout();
    QJsonObject state();
    QJsonObject messages(const QString &channel, qint64 since);
    QJsonObject channelTime(const QString &channel);
    QJsonObject users(const QString &channel);
    QJsonObject send(const QString &text);
    QJsonObject setActive(const QString &channel);
    QJsonObject setAway(bool away);

    QString lastError;
    QJsonObject lastLogin;     // the server's answer to the last successful login (motd, default channel ...)
private:
    QNetworkReply *startPost(const QString &action, const QJsonObject &params);
    QJsonObject parseReply(QNetworkReply *reply, bool timedOut);
    QNetworkAccessManager m_net;
    QString m_base, m_token, m_nick;
    int m_timeoutMs = 15000;
};

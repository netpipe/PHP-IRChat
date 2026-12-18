#include "chatapi.h"
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QUrlQuery>
#include <QEventLoop>
#include <QTimer>
#include <QJsonDocument>

ChatApi::ChatApi(QObject *parent) : QObject(parent) {}

QNetworkReply *ChatApi::startPost(const QString &action, const QJsonObject &params) {
    QUrlQuery q;
    q.addQueryItem("action", action);
    for (auto it = params.begin(); it != params.end(); ++it)
        q.addQueryItem(it.key(), it.value().toVariant().toString());
    if (!m_token.isEmpty()) q.addQueryItem("token", m_token);
    QNetworkRequest req((QUrl(m_base)));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");
    return m_net.post(req, q.toString(QUrl::FullyEncoded).toUtf8());
}

QJsonObject ChatApi::parseReply(QNetworkReply *reply, bool timedOut) {
    if (timedOut) return {{"error", "Request timed out"}};
    QByteArray body = reply->readAll();
    QNetworkReply::NetworkError nerr = reply->error();
    if (nerr != QNetworkReply::NoError && body.isEmpty()) return {{"error", "Network error: " + QString::number(nerr)}};
    QJsonParseError pe;
    QJsonDocument doc = QJsonDocument::fromJson(body, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject())
        return {{"error", "Bad reply from server: " + QString::fromUtf8(body.left(160))}};
    return doc.object();
}

// Blocking POST (form-encoded) with a timeout. Adds the auth token automatically.
QJsonObject ChatApi::post(const QString &action, const QJsonObject &params) {
    lastError.clear();
    QNetworkReply *reply = startPost(action, params);
    QEventLoop loop;
    QTimer timer; timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timer.start(m_timeoutMs);
    loop.exec();
    bool timedOut = !timer.isActive();
    timer.stop();
    if (timedOut) reply->abort();
    QJsonObject o = parseReply(reply, timedOut);
    reply->deleteLater();
    if (o.contains("error")) lastError = o.value("error").toString();
    return o;
}

void ChatApi::postAsync(const QString &action, const QJsonObject &params, Callback cb) {
    QNetworkReply *reply = startPost(action, params);
    auto *timedOut = new bool(false);
    QTimer::singleShot(m_timeoutMs, reply, [reply, timedOut]() { if (reply->isRunning()) { *timedOut = true; reply->abort(); } });
    connect(reply, &QNetworkReply::finished, this, [this, reply, timedOut, cb]() {
        QJsonObject o = parseReply(reply, *timedOut);
        delete timedOut;
        reply->deleteLater();
        if (cb) cb(o);
    });
}

bool ChatApi::login(const QString &nick, QString &err, bool joinDefault) {
    m_token.clear();
    QJsonObject r = post("login", {{"nick", nick}, {"join_default", joinDefault ? "1" : "0"}});
    if (r.contains("error")) { err = r.value("error").toString(); return false; }
    m_token = r.value("token").toString();
    m_nick = r.value("nick").toString();
    lastLogin = r;
    if (m_token.isEmpty()) { err = "Server did not return a token (update the PHP side)."; return false; }
    return true;
}

void ChatApi::loginAsync(const QString &nick, std::function<void(bool, const QString &)> cb, bool joinDefault) {
    postAsync("login", {{"nick", nick}, {"join_default", joinDefault ? "1" : "0"}}, [this, cb](const QJsonObject &r) {
        if (r.contains("error")) { if (cb) cb(false, r.value("error").toString()); return; }
        const QString tok = r.value("token").toString();
        if (tok.isEmpty()) { if (cb) cb(false, "Server did not return a token"); return; }
        m_token = tok;
        m_nick = r.value("nick").toString();
        lastLogin = r;
        if (cb) cb(true, QString());
    });
}

void ChatApi::logout() { if (loggedIn()) post("logout", {}); m_token.clear(); m_nick.clear(); }

QJsonObject ChatApi::state() { return post("state", {}); }
QJsonObject ChatApi::messages(const QString &channel, qint64 since) { return post("messages", {{"channel", channel}, {"since", QString::number(since)}}); }
QJsonObject ChatApi::channelTime(const QString &channel) { return post("channel_time", {{"channel", channel}}); }
QJsonObject ChatApi::users(const QString &channel) { return post("users", {{"channel", channel}}); }
QJsonObject ChatApi::send(const QString &text) { return post("send", {{"text", text}}); }
QJsonObject ChatApi::setActive(const QString &channel) { return post("set_active", {{"channel", channel}}); }
QJsonObject ChatApi::setAway(bool away) { return post("set_away", {{"away", away ? "1" : "0"}}); }

#include "chatapi.h"
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QUrlQuery>
#include <QEventLoop>
#include <QTimer>
#include <QJsonDocument>

ChatApi::ChatApi(QObject *parent) : QObject(parent) {}

// Blocking POST (form-encoded) with a timeout. Adds the auth token automatically.
QJsonObject ChatApi::post(const QString &action, const QJsonObject &params) {
    lastError.clear();
    QUrlQuery q;
    q.addQueryItem("action", action);
    for (auto it = params.begin(); it != params.end(); ++it)
        q.addQueryItem(it.key(), it.value().toVariant().toString());
    if (!m_token.isEmpty()) q.addQueryItem("token", m_token);

    QNetworkRequest req((QUrl(m_base)));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");
    QNetworkReply *reply = m_net.post(req, q.toString(QUrl::FullyEncoded).toUtf8());

    QEventLoop loop;
    QTimer timer; timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timer.start(m_timeoutMs);
    loop.exec();

    if (!timer.isActive()) { reply->abort(); reply->deleteLater(); lastError = "Request timed out"; return {{"error", lastError}}; }
    timer.stop();

    QByteArray body = reply->readAll();
    QNetworkReply::NetworkError nerr = reply->error();
    reply->deleteLater();
    if (nerr != QNetworkReply::NoError && body.isEmpty()) { lastError = "Network error: " + QString::number(nerr); return {{"error", lastError}}; }

    QJsonParseError pe;
    QJsonDocument doc = QJsonDocument::fromJson(body, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        lastError = "Bad reply from server: " + QString::fromUtf8(body.left(160));
        return {{"error", lastError}};
    }
    QJsonObject o = doc.object();
    if (o.contains("error")) lastError = o.value("error").toString();
    return o;
}

bool ChatApi::login(const QString &nick, QString &err) {
    m_token.clear();
    QJsonObject r = post("login", {{"nick", nick}});
    if (r.contains("error")) { err = r.value("error").toString(); return false; }
    m_token = r.value("token").toString();
    m_nick = r.value("nick").toString();
    if (m_token.isEmpty()) { err = "Server did not return a token (update the PHP side)."; return false; }
    return true;
}

void ChatApi::logout() { if (loggedIn()) post("logout", {}); m_token.clear(); m_nick.clear(); }

QJsonObject ChatApi::state() { return post("state", {}); }
QJsonObject ChatApi::messages(const QString &channel, qint64 since) { return post("messages", {{"channel", channel}, {"since", QString::number(since)}}); }
QJsonObject ChatApi::channelTime(const QString &channel) { return post("channel_time", {{"channel", channel}}); }
QJsonObject ChatApi::users(const QString &channel) { return post("users", {{"channel", channel}}); }
QJsonObject ChatApi::send(const QString &text) { return post("send", {{"text", text}}); }
QJsonObject ChatApi::setActive(const QString &channel) { return post("set_active", {{"channel", channel}}); }
QJsonObject ChatApi::setAway(bool away) { return post("set_away", {{"away", away ? "1" : "0"}}); }

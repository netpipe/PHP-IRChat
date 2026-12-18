#include "botengine.h"
#include "minibot.h"

BotEngine::BotEngine(QObject *parent) : QObject(parent) {}
BotEngine::~BotEngine() { stop(); }

static BotEngine *self(void *ctx) { return static_cast<BotEngine *>(ctx); }

void BotEngine::cbPrint(void *ctx, const char *text) { emit self(ctx)->output(QString::fromUtf8(text), false); }

// "#chan" stays a channel; "@pm_nick" stays; "@nick" or "nick" becomes a private message.
QString BotEngine::toTarget(const QString &t) {
    QString s = t.trimmed();
    if (s.startsWith("#") || s.startsWith("@pm_")) return s;
    if (s.startsWith("@")) s = s.mid(1);
    return "@pm_" + s;
}

void BotEngine::cbSend(void *ctx, const char *target, const char *text) {
    BotEngine *b = self(ctx);
    QString t = target ? toTarget(QString::fromUtf8(target))
                       : (!b->m_replyTarget.isEmpty() ? b->m_replyTarget : (b->channelFn ? b->channelFn() : QString()));
    if (t.isEmpty()) { emit b->output("send(): no channel to send to yet", true); return; }
    emit b->sendRequested(t, QString::fromUtf8(text));
}

void BotEngine::cbSetAway(void *ctx, int away) { emit self(ctx)->awayRequested(away != 0); }
int BotEngine::cbIsAway(void *ctx) { BotEngine *b = self(ctx); return b->awayFn && b->awayFn() ? 1 : 0; }

const char *BotEngine::cbNick(void *ctx) {
    BotEngine *b = self(ctx);
    b->m_nickBuf = (b->nickFn ? b->nickFn() : QString()).toUtf8();
    return b->m_nickBuf.constData();
}

const char *BotEngine::cbChannel(void *ctx) {
    BotEngine *b = self(ctx);
    QString c = b->channelFn ? b->channelFn() : QString();
    if (c.startsWith("@pm_")) c = "@" + c.mid(4);       // scripts see PMs as "@nick"
    b->m_chanBuf = c.toUtf8();
    return b->m_chanBuf.constData();
}

int BotEngine::cbFetch(void *ctx, const char *url, const char *handler) {
    BotEngine *b = self(ctx);
    if (!b->fetchFn) { minibot_set_error("fetch() is not available"); return -1; }
    QString err;
    int id = b->fetchFn(QString::fromUtf8(url), QString::fromUtf8(handler), b->m_replyTarget, err);
    if (id <= 0) { minibot_set_error(err.toUtf8().constData()); return -1; }
    return id;
}

int BotEngine::cbRun(void *ctx, const char *cmd, const char *handler) {
    BotEngine *b = self(ctx);
    if (!b->runFn) { minibot_set_error("run() is not available"); return -1; }
    QString err;
    int id = b->runFn(QString::fromUtf8(cmd), QString::fromUtf8(handler), b->m_replyTarget, err);
    if (id <= 0) { minibot_set_error(err.toUtf8().constData()); return -1; }
    return id;
}

void BotEngine::callHandler(const QString &handler, const QString &url, int status, const QString &text, const QString &replyTarget) {
    if (!running()) return;
    m_replyTarget = replyTarget;
    QByteArray h = handler.toUtf8(), u = url.toUtf8(), t = text.toUtf8();
    int rc = minibot_call(h.constData(), u.constData(), status, t.constData());
    if (rc < 0) {
        m_error = QString::fromUtf8(minibot_error());
        emit output(handler + "() error: " + m_error, true);
    } else if (rc == 1) {
        emit output("result arrived but " + handler + "() no longer exists", true);
    }
    m_replyTarget.clear();
}

bool BotEngine::start(const QString &script) {
    MiniBotHost h;
    h.ctx = this;
    h.print = &BotEngine::cbPrint;
    h.send = &BotEngine::cbSend;
    h.set_away = &BotEngine::cbSetAway;
    h.is_away = &BotEngine::cbIsAway;
    h.my_nick = &BotEngine::cbNick;
    h.current_channel = &BotEngine::cbChannel;
    h.fetch = &BotEngine::cbFetch;
    h.run = &BotEngine::cbRun;
    m_replyTarget.clear();
    QByteArray src = script.toUtf8();
    if (minibot_start(&h, src.constData()) < 0) {
        m_error = QString::fromUtf8(minibot_error());
        emit output("Script error: " + m_error, true);
        return false;
    }
    m_error.clear();
    return true;
}

void BotEngine::stop() { minibot_stop(); m_replyTarget.clear(); }
bool BotEngine::running() const { return minibot_running() != 0; }
bool BotEngine::hasHandler() const { return minibot_has_handler() != 0; }

void BotEngine::deliver(const QString &channel, const QString &nick, const QString &text, const QString &replyTarget) {
    if (!running()) return;
    m_replyTarget = replyTarget;
    QByteArray c = channel.toUtf8(), n = nick.toUtf8(), t = text.toUtf8();
    if (minibot_on_message(c.constData(), n.constData(), t.constData()) < 0) {
        m_error = QString::fromUtf8(minibot_error());
        emit output("on_message error: " + m_error, true);
    }
    m_replyTarget.clear();
}

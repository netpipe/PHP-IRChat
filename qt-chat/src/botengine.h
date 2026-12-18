// BotEngine: runs the miniPython bot script (see minibot.c) on the GUI thread.
// The script never touches the network itself: send()/set_away() only emit signals, and
// MainWindow queues the real API calls (rate-limited), so a bot can't block or flood the chat.
#pragma once
#include <QObject>
#include <QString>
#include <functional>

class BotEngine : public QObject {
    Q_OBJECT
public:
    explicit BotEngine(QObject *parent = nullptr);
    ~BotEngine() override;

    bool start(const QString &script);           // false = load error (see lastError())
    void stop();
    bool running() const;
    bool hasHandler() const;
    QString lastError() const { return m_error; }

    // Hand one new message to on_message(). Replies from send() go back to replyTarget.
    void deliver(const QString &channel, const QString &nick, const QString &text, const QString &replyTarget);

    // What the script sees from my_nick(), current_channel(), is_away().
    std::function<QString()> nickFn, channelFn;
    std::function<bool()> awayFn;
    // fetch(url, handler) from the script: return a request id > 0, or 0 and set err. The reply target
    // (where send() goes) is handed over so the handler can answer in the same channel / PM later.
    std::function<int(const QString &url, const QString &handler, const QString &replyTarget, QString &err)> fetchFn;

    // run(cmd, handler) from the script: same contract as fetchFn (request id > 0, or 0 and err).
    std::function<int(const QString &cmd, const QString &handler, const QString &replyTarget, QString &err)> runFn;

    // Deliver a finished fetch: calls handler(url, status, text) with send() going to replyTarget.
    // (run() results use it too: handler(cmd, exit_code, output).)
    void callHandler(const QString &handler, const QString &url, int status, const QString &text, const QString &replyTarget);

signals:
    void output(const QString &line, bool isError);
    void sendRequested(const QString &target, const QString &text);   // target: #chan or @pm_nick
    void awayRequested(bool away);

private:
    static void cbPrint(void *ctx, const char *text);
    static void cbSend(void *ctx, const char *target, const char *text);
    static void cbSetAway(void *ctx, int away);
    static int cbIsAway(void *ctx);
    static const char *cbNick(void *ctx);
    static const char *cbChannel(void *ctx);
    static int cbFetch(void *ctx, const char *url, const char *handler);
    static int cbRun(void *ctx, const char *cmd, const char *handler);
    static QString toTarget(const QString &t);

    QString m_error, m_replyTarget;
    QByteArray m_nickBuf, m_chanBuf;   // keep strings alive while the script reads them
};

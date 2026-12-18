#pragma once
#include <QWidget>
#include <QMap>
#include <QSet>
#include <QList>
#include <QPair>
#include "chatapi.h"

namespace Ui { class MainWindow; }

class QLineEdit; class QListWidget; class QTextEdit; class QLabel; class QCheckBox;
class BotEngine; class QTabWidget; class QSystemTrayIcon; class QMenu; class QTimer; class QPushButton; class QApplication;

class MainWindow : public QWidget {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;
    // Load a Qt stylesheet (.qss) and apply it to the whole app. Returns false if the file can't be read.
    static bool loadStyleSheet(const QString &sheet_name);
private slots:
    void doConnect();
    void doPoll();
    void onSend();
    void onChannelClicked();
    void onUserDoubleClicked();
    void onAwayToggled(bool);
    void doDisconnect();
    void onPickStyle();
    void onThemeChosen(int index);
private:
    void setupConnections();
    QStringList autojoinChannels() const;
public:
    // Folders scanned for *.qss themes: themes/ and styles/ next to the program.
    static QStringList themeDirs();
    void restoreWindow();          // un-minimize / un-hide and bring to front (tray, Dock click)
    bool trayActive() const;       // tray icon is showing and "minimize and close to tray" is on
    void scanThemes();   // (re)fill the Theme dropdown
private:
    void switchTo(const QString &channel);
    void fillUsers(const QString &channel, const QJsonObject &u);
    void refreshUsersNow();
    void fetchActive();
    void appendMessages(const QJsonArray &msgs, bool live = false);   // live = new (not history) -> also to the bot
    void refreshChannels();
    void applyState(const QJsonObject &st);
    void selectActiveRow();
    void setStatus(const QString &s);
    void setConnectedUi(bool connected);
    // ---- connection watch / auto-reconnect ----
    bool pollReply(const QJsonObject &r);   // false = no usable answer (offline / logged out)
    void reconnect();                       // rejoin the channels we were in (log in again if needed)
    void updateConnUi();
    bool connLost = false;                  // the server stopped answering (or we were asleep / timed out)
    bool reconnecting = false;
    QStringList joinedChannels;             // channels we were in, from the last good refresh
    class QElapsedTimer *lastOk = nullptr;  // time since the last answer from the server

    Ui::MainWindow *ui = nullptr;    // widgets come from mainwindow.ui (edit it in Qt Creator's designer)
    ChatApi api;
    QTabWidget *tabs = nullptr;      // tab 1 = Connect (login + settings), tab 2 = Chat
    // shortcuts to the .ui widgets (same object names as in mainwindow.ui)
    // login page
    QLineEdit *serverEdit = nullptr, *nickEdit = nullptr, *autojoinEdit = nullptr; QLabel *loginError = nullptr;
    // chat page
    QListWidget *channelList = nullptr, *userList = nullptr;
    QTextEdit *messageView = nullptr;
    QLineEdit *input = nullptr;
    QLabel *titleLabel = nullptr, *statusLabel = nullptr;
    QCheckBox *awayBox = nullptr;
    QTimer *pollTimer = nullptr;
    QString active = "#lobby";
    QMap<QString, qint64> lastId;   // per channel/PM: last message id seen
    QSet<QString> pmTabs;           // PM conversations open this session (persist even when read)
    bool busy = false;           // a user action (blocking API calls) is running
    bool pollInFlight = false;   // the async background refresh is waiting for replies
    bool usersDirty = false;     // a join/quit/timeout message arrived: refresh the nick list
    int usersPollCount = 0;
    quint64 viewGen = 0;         // bumped on every channel switch / connect, so late poll replies are dropped
    QSystemTrayIcon *tray = nullptr;
    QMap<QString, int> lastUnread;   // to notify (tray balloon) when a new PM arrives while hidden
    bool quitting = false;
    bool trayHintShown = false;
    void setupTray();
    void hideToTray();

    // ---- bot (miniPython, Bot tab) ----
    BotEngine *bot = nullptr;
    qint64 botBaseline = -1;              // only messages newer than this go to the bot (server max_id when it started)
    bool botPmSupport = false;            // server is new enough: max_id in state + send(channel=...)
    QMap<QString, qint64> botSeen;        // per #channel / @pm_nick: newest id already given to the bot
    QMap<QString, int> botUnread;         // PMs the bot read in the background: keeps your unread badge
    QSet<QString> botPmInFlight;
    QList<QPair<QString, QString>> botOutbox;   // queued bot messages: (target, text)
    QTimer *botSendTimer = nullptr;
    // fetch() for bot scripts
    class QNetworkAccessManager *botNet = nullptr;
    int botFetchSeq = 0, botFetchActive = 0;
    QList<qint64> botFetchTimes;          // start times in the last minute (rate limit)
    quint64 botGen = 0;                   // bumped when the bot (re)starts/stops: late results are dropped
    int botFetch(const QString &url, const QString &handler, const QString &replyTarget, QString &err);
    static bool isLocalAddress(const class QHostAddress &a);
    void setupBot();
    void startBot();
    void stopBot(const QString &why);
    void botLog(const QString &line, bool error = false);
    void botFetchBaseline();
    void botDeliver(const QString &chanKey, const QJsonObject &m);
    void botCheckPms(const QJsonObject &st);
    void botSendNext();
    // ---- milestone 1 ----
    int botRun(const QString &cmd, const QString &handler, const QString &replyTarget, QString &err);
    int botRunSeq = 0, botRunActive = 0;
    QList<qint64> botRunTimes;
    QStringList sentHistory;                 // up / down arrow in the input box
    int historyPos = 0;
    QString historyDraft;
    QMap<QString, QString> chanKeys;         // channel passwords we know (Autojoin #chan:pw, typed or asked)
    bool motdOpen = false;
    bool askMotd(const QString &text);       // "I agree" (true) / "Leave" (false)
    QString joinCommand(const QString &channel) const;   // "/join #chan" + its password if we know it
protected:
    bool eventFilter(QObject *obj, QEvent *e) override;
    void changeEvent(QEvent *e) override;
    void closeEvent(QCloseEvent *e) override;
};

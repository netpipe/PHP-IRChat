#pragma once
#include <QWidget>
#include <QMap>
#include <QSet>
#include "chatapi.h"

class QLineEdit; class QListWidget; class QTextEdit; class QLabel; class QCheckBox;
class QStackedWidget; class QTimer; class QPushButton;

class MainWindow : public QWidget {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
private slots:
    void doConnect();
    void doPoll();
    void onSend();
    void onChannelClicked();
    void onUserDoubleClicked();
    void onAwayToggled(bool);
    void doDisconnect();
private:
    void buildLogin();
    void buildChat();
    void switchTo(const QString &channel);
    void fetchActive();
    void appendMessages(const QJsonArray &msgs);
    void refreshChannels();
    void setStatus(const QString &s);

    ChatApi api;
    QStackedWidget *stack = nullptr;
    // login page
    QLineEdit *serverEdit = nullptr, *nickEdit = nullptr; QLabel *loginError = nullptr;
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
    bool polling = false;
};

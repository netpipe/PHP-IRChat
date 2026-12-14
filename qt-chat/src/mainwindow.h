#pragma once
#include <QWidget>
#include <QMap>
#include <QSet>
#include "chatapi.h"

namespace Ui { class MainWindow; }

class QLineEdit; class QListWidget; class QTextEdit; class QLabel; class QCheckBox;
class QTabWidget; class QTimer; class QPushButton; class QApplication;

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
    void scanThemes();   // (re)fill the Theme dropdown
private:
    void switchTo(const QString &channel);
    void fetchActive();
    void appendMessages(const QJsonArray &msgs);
    void refreshChannels();
    void selectActiveRow();
    void setStatus(const QString &s);
    void setConnectedUi(bool connected);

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
    bool polling = false;
};

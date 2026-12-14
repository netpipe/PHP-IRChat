#include "mainwindow.h"
#include "ui_mainwindow.h"
#include <QApplication>
#include <QFile>
#include <QFileDialog>
#include <QRegExp>
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QTextEdit>
#include <QLabel>
#include <QCheckBox>
#include <QPushButton>
#include <QTabWidget>
#include <QSplitter>
#include <QTimer>
#include <QJsonArray>
#include <QDateTime>
#include <QScrollBar>
#include <QSettings>
#include <QScopedValueRollback>

MainWindow::MainWindow(QWidget *parent) : QWidget(parent), ui(new Ui::MainWindow), api(this) {
    ui->setupUi(this);
    // shortcuts so the rest of the code reads the same as before
    tabs = ui->tabs;
    serverEdit = ui->serverEdit; nickEdit = ui->nickEdit; autojoinEdit = ui->autojoinEdit; loginError = ui->loginError;
    channelList = ui->channelList; userList = ui->userList; messageView = ui->messageView;
    input = ui->input; titleLabel = ui->titleLabel; statusLabel = ui->statusLabel; awayBox = ui->awayBox;
    ui->splitter->setStretchFactor(1, 1);
    ui->splitter->setSizes({170, 560, 170});   // no empty gap next to the side lists

    QSettings s;
    serverEdit->setText(s.value("server", "http://127.0.0.1:8000/index.php").toString());
    nickEdit->setText(s.value("nick").toString());
    autojoinEdit->setText(s.value("autojoin").toString());

    scanThemes();
    setupConnections();
    setConnectedUi(false);
}

MainWindow::~MainWindow() { delete ui; }

void MainWindow::setupConnections() {
    connect(ui->connectBtn, &QPushButton::clicked, this, &MainWindow::doConnect);
    connect(nickEdit, &QLineEdit::returnPressed, this, &MainWindow::doConnect);
    connect(autojoinEdit, &QLineEdit::returnPressed, this, &MainWindow::doConnect);
    connect(ui->styleBtn, &QPushButton::clicked, this, &MainWindow::onPickStyle);
    connect(ui->themeBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MainWindow::onThemeChosen);
    connect(ui->sendBtn, &QPushButton::clicked, this, &MainWindow::onSend);
    connect(input, &QLineEdit::returnPressed, this, &MainWindow::onSend);
    connect(channelList, &QListWidget::itemClicked, this, &MainWindow::onChannelClicked);
    connect(userList, &QListWidget::itemDoubleClicked, this, &MainWindow::onUserDoubleClicked);
    connect(awayBox, &QCheckBox::toggled, this, &MainWindow::onAwayToggled);
    connect(ui->disconnectBtn, &QPushButton::clicked, this, &MainWindow::doDisconnect);
}

// Based on your loadStyleSheet(): reads a .qss file and applies it to the whole application.
bool MainWindow::loadStyleSheet(const QString &sheet_name) {
    QFile file(sheet_name);
    if (!file.open(QFile::ReadOnly)) return false;
    QString styleSheet = QString::fromUtf8(file.readAll());
    qApp->setStyleSheet(styleSheet);
    return true;
}

QStringList MainWindow::themeDirs() {
    QDir app(QApplication::applicationDirPath());
    return { app.filePath("themes"), app.filePath("styles") };
}

// Fills the Theme dropdown: "System default" + every *.qss in the theme folders (sorted by name),
// plus the currently saved stylesheet if it lives somewhere else. Selects the one in use.
void MainWindow::scanThemes() {
    QComboBox *box = ui->themeBox;
    QSettings s;
    QString current = s.value("stylesheet").toString();
    bool was = box->blockSignals(true);
    box->clear();
    box->addItem("System default", QString());
    QStringList seen;
    for (const QString &dir : themeDirs()) {
        for (const QFileInfo &fi : QDir(dir).entryInfoList({"*.qss"}, QDir::Files | QDir::Readable, QDir::Name)) {
            QString path = fi.absoluteFilePath();
            if (seen.contains(path)) continue;
            seen << path;
            box->addItem(fi.completeBaseName(), path);
        }
    }
    if (!current.isEmpty() && !seen.contains(QFileInfo(current).absoluteFilePath()) && QFileInfo::exists(current))
        box->addItem(QFileInfo(current).completeBaseName() + " (custom)", QFileInfo(current).absoluteFilePath());
    int idx = current.isEmpty() ? 0 : box->findData(QFileInfo(current).absoluteFilePath());
    box->setCurrentIndex(idx < 0 ? 0 : idx);
    box->blockSignals(was);
}

void MainWindow::onThemeChosen(int index) {
    QString path = ui->themeBox->itemData(index).toString();
    QSettings s;
    if (path.isEmpty()) { qApp->setStyleSheet(QString()); s.setValue("stylesheet", QString()); loginError->setText(""); return; }
    if (loadStyleSheet(path)) { s.setValue("stylesheet", path); loginError->setText(""); }
    else loginError->setText("Could not read " + path);
}

void MainWindow::onPickStyle() {
    QSettings s;
    QString start = s.value("stylesheet").toString();
    if (start.isEmpty()) start = themeDirs().first();
    QString f = QFileDialog::getOpenFileName(this, "Load stylesheet", start,
                                             "Qt stylesheets (*.qss *.css);;All files (*)");
    if (f.isEmpty()) return;
    if (loadStyleSheet(f)) { s.setValue("stylesheet", f); loginError->setText(""); scanThemes(); }
    else loginError->setText("Could not read " + f);
}

// "#a, #b c" -> ["#a","#b","#c"]: commas or spaces, '#' added if missing, duplicates dropped.
QStringList MainWindow::autojoinChannels() const {
    QStringList out;
    for (QString c : autojoinEdit->text().split(QRegExp("[,\\s]+"), QString::SkipEmptyParts)) {
        c = c.trimmed().toLower();
        if (!c.startsWith("#")) c.prepend("#");
        if (c.length() > 1 && !out.contains(c)) out << c;
    }
    return out.mid(0, 10);   // stay well under the server's flood limit
}

// Chat tab is only usable while connected. Connecting jumps to it; disconnecting goes back to Connect.
// While connected the Connect button is locked so you can't log in twice; the theme can still change.
void MainWindow::setConnectedUi(bool connected) {
    tabs->setTabEnabled(1, connected);
    tabs->setTabText(1, connected && !api.nick().isEmpty() ? "Chat - " + api.nick() : "Chat");
    ui->connectBtn->setEnabled(!connected);
    ui->connectBtn->setText(connected ? "Connected" : "Connect");
    serverEdit->setEnabled(!connected); nickEdit->setEnabled(!connected); autojoinEdit->setEnabled(!connected);
    tabs->setCurrentIndex(connected ? 1 : 0);
}

void MainWindow::setStatus(const QString &s) { if (statusLabel) statusLabel->setText(s); }

void MainWindow::doConnect() {
    QString url = serverEdit->text().trimmed(), nick = nickEdit->text().trimmed();
    if (url.isEmpty() || nick.isEmpty()) { loginError->setText("Enter a server URL and a nickname."); return; }
    api.setServer(url);
    QString err;
    if (!api.login(nick, err)) { loginError->setText(err); return; }
    QSettings s; s.setValue("server", url); s.setValue("nick", nick); s.setValue("autojoin", autojoinEdit->text().trimmed());
    lastId.clear();
    pmTabs.clear();
    active = "#lobby";
    setConnectedUi(true);       // enables the Chat tab and jumps to it
    // autojoin: /join each listed channel, then open the first one that worked
    QString first, failed;
    for (const QString &ch : autojoinChannels()) {
        QJsonObject r = api.send("/join " + ch);
        if (r.contains("error")) { failed += (failed.isEmpty() ? "" : ", ") + ch + " (" + r.value("error").toString() + ")"; continue; }
        if (first.isEmpty()) first = r.value("switch_channel").toString(ch);
    }
    refreshChannels();
    switchTo(first.isEmpty() ? "#lobby" : first);
    setStatus(failed.isEmpty() ? "" : "Could not autojoin: " + failed);
    if (!pollTimer) { pollTimer = new QTimer(this); connect(pollTimer, &QTimer::timeout, this, &MainWindow::doPoll); }
    pollTimer->start(2000);
}

void MainWindow::doDisconnect() {
    if (pollTimer) pollTimer->stop();
    api.logout();
    messageView->clear(); channelList->clear(); userList->clear();
    setConnectedUi(false);
}

void MainWindow::refreshChannels() {
    QJsonObject st = api.state();
    if (st.contains("error")) { setStatus(st.value("error").toString()); return; }
    // unread counts per PM nick (the server only lists PMs that have unread messages)
    QMap<QString, int> unread;
    for (const QJsonValue &p : st.value("unread_pms").toArray()) {
        QJsonObject pm = p.toObject();
        unread[pm.value("nick").toString()] = pm.value("cnt").toInt();
        pmTabs.insert(pm.value("nick").toString());   // a new PM opens a tab and keeps it
    }
    channelList->blockSignals(true);
    channelList->clear();
    for (const QJsonValue &c : st.value("channels").toArray())
        channelList->addItem(c.toObject().value("name").toString());
    // every open PM tab stays listed, read or not, with an unread badge when there is one
    QStringList nicks = pmTabs.values(); nicks.sort();
    for (const QString &nick : nicks) {
        int cnt = unread.value(nick, 0);
        channelList->addItem(QString("@%1%2").arg(nick).arg(cnt > 0 ? QString(" (%1)").arg(cnt) : QString()));
    }
    selectActiveRow();   // keep the current conversation highlighted after the rebuild
    channelList->blockSignals(false);
}

void MainWindow::selectActiveRow() {
    QString want = active.startsWith("@pm_") ? ("@" + active.mid(4)) : active;
    bool was = channelList->blockSignals(true);
    for (int i = 0; i < channelList->count(); ++i) {
        QString t = channelList->item(i)->text();
        if (t == want || t.startsWith(want + " ")) { channelList->setCurrentRow(i); break; }
    }
    channelList->blockSignals(was);
}

void MainWindow::switchTo(const QString &channel) {
    active = channel;
    if (channel.startsWith("@pm_")) pmTabs.insert(channel.mid(4));
    titleLabel->setText(channel.startsWith("@pm_") ? ("Private chat with " + channel.mid(4)) : channel);
    selectActiveRow();
    messageView->clear();
    userList->clear();
    api.setActive(channel);
    lastId[channel] = 0;
    // load history + users
    QJsonObject m = api.messages(channel, 0);
    if (!m.contains("error")) appendMessages(m.value("messages").toArray());
    if (!channel.startsWith("@")) {
        QJsonObject u = api.users(channel);
        if (!u.contains("error")) {
            userList->clear();
            for (const QJsonValue &uv : u.value("users").toArray()) {
                QJsonObject uo = uv.toObject();
                QString prefix = uo.value("mode").toString() == "o" ? "@" : (uo.value("mode").toString() == "v" ? "+" : "");
                QString away = uo.value("away").toInt() == 1 ? " (away)" : "";
                userList->addItem(prefix + uo.value("nick").toString() + away);
            }
            QString topic = u.value("topic").toString();
            titleLabel->setText(topic.isEmpty() ? channel : channel + "  -  " + topic);
        }
    }
}

void MainWindow::appendMessages(const QJsonArray &msgs) {
    for (const QJsonValue &mv : msgs) {
        QJsonObject m = mv.toObject();
        QString t = QDateTime::fromSecsSinceEpoch(m.value("timestamp").toVariant().toLongLong()).toString("HH:mm");
        QString nick = m.value("from_nick").toString();
        QString content = m.value("content").toString().toHtmlEscaped();
        QString type = m.value("msg_type").toString();
        QString line;
        if (type == "system") line = QString("<span style='color:#888'>[%1] %2</span>").arg(t, content);
        else if (type == "action") line = QString("[%1] <i>* %2 %3</i>").arg(t, nick.toHtmlEscaped(), content);
        else line = QString("[%1] &lt;<b>%2</b>&gt; %3").arg(t, nick.toHtmlEscaped(), content);
        messageView->append(line);
        qint64 id = m.value("id").toVariant().toLongLong();
        if (id > lastId.value(active, 0)) lastId[active] = id;
    }
    messageView->verticalScrollBar()->setValue(messageView->verticalScrollBar()->maximum());
}

void MainWindow::fetchActive() {
    // for a channel, check channel_time first (cheap) and only pull messages when there is something
    // new; for a PM there is no channel_time, so fetch directly since the last id we have.
    if (!active.startsWith("@")) {
        QJsonObject ct = api.channelTime(active);
        if (ct.contains("error") || ct.value("last_id").toVariant().toLongLong() <= lastId.value(active, 0)) return;
    }
    QJsonObject m = api.messages(active, lastId.value(active, 0));
    if (!m.contains("error")) appendMessages(m.value("messages").toArray());
}

void MainWindow::doPoll() {
    if (polling) return;
    QScopedValueRollback<bool> guard(polling, true);
    fetchActive();
    refreshChannels();
}

void MainWindow::onSend() {
    if (polling) return;                      // don't re-enter while a blocking API call is running
    QScopedValueRollback<bool> guard(polling, true);
    QString text = input->text();
    if (text.trimmed().isEmpty()) { input->clear(); return; }
    input->clear();
    QJsonObject r = api.send(text);
    if (r.contains("error")) { setStatus("Error: " + r.value("error").toString()); input->setText(text); return; }
    setStatus("");
    if (r.contains("list")) {               // /help, /who, /list output
        for (const QJsonValue &l : r.value("list").toArray())
            messageView->append("<span style='color:#2c7'>" + l.toString().toHtmlEscaped() + "</span>");
    }
    if (r.contains("switch_channel")) { refreshChannels(); switchTo(r.value("switch_channel").toString()); return; }
    fetchActive();                          // pick up our own message immediately
}

void MainWindow::onUserDoubleClicked() {
    if (polling) return;                      // don't re-enter while a blocking API call is running
    QScopedValueRollback<bool> guard(polling, true);
    if (!userList->currentItem()) return;
    QString t = userList->currentItem()->text();
    while (t.startsWith("@") || t.startsWith("+")) t = t.mid(1);   // strip op/voice prefix
    QString nick = t.section(" (", 0, 0).trimmed();                // drop " (away)"
    if (nick.isEmpty() || nick == api.nick()) return;              // not yourself
    pmTabs.insert(nick);
    refreshChannels();
    switchTo("@pm_" + nick);
}

void MainWindow::onChannelClicked() {
    if (polling) return;                      // don't re-enter while a blocking API call is running
    QScopedValueRollback<bool> guard(polling, true);
    QString name = channelList->currentItem()->text();
    if (name.startsWith("@")) {              // PM item "@nick (n)" -> "@pm_nick"
        QString nick = name.mid(1).section(' ', 0, 0);
        switchTo("@pm_" + nick);
    } else {
        switchTo(name);
    }
}

void MainWindow::onAwayToggled(bool on) {
    if (polling) return;
    QScopedValueRollback<bool> guard(polling, true);
    QJsonObject r = api.setAway(on);
    setStatus(r.contains("error") ? r.value("error").toString() : (on ? "You are marked away." : ""));
}

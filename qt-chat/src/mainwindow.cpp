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
#include <QEvent>
#include <QCloseEvent>
#include <QSystemTrayIcon>
#include <QMenu>
#include <QAction>
#include <QPainter>
#include <QPixmap>
#include <QIcon>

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
    ui->trayBox->setChecked(s.value("tray", false).toBool());

    scanThemes();
    setupTray();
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
    connect(ui->trayBox, &QCheckBox::toggled, this, [](bool on) { QSettings().setValue("tray", on); });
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

// ---- tray (menu bar on macOS, system tray on Windows/Linux) ----
static QIcon makeTrayIcon() {
    QPixmap pm(64, 64); pm.fill(Qt::transparent);
    QPainter p(&pm); p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(QColor("#3d6fb4")); p.setPen(Qt::NoPen);
    p.drawRoundedRect(QRectF(4, 6, 56, 40), 10, 10);                      // speech bubble
    QPolygonF tail; tail << QPointF(16, 44) << QPointF(14, 58) << QPointF(30, 44); p.drawPolygon(tail);
    p.setBrush(Qt::white);
    for (int i = 0; i < 3; ++i) p.drawEllipse(QPointF(20 + i * 12, 26), 4.5, 4.5);   // "..."
    return QIcon(pm);
}

void MainWindow::setupTray() {
    if (!QSystemTrayIcon::isSystemTrayAvailable()) {
        ui->trayBox->setEnabled(false);
        ui->trayBox->setToolTip("No system tray / menu bar area is available on this desktop.");
        return;
    }
    tray = new QSystemTrayIcon(makeTrayIcon(), this);
    tray->setToolTip("EVOTE Chat");
    QMenu *menu = new QMenu(this);
    menu->addAction("Show EVOTE Chat", this, &MainWindow::restoreWindow);
    menu->addSeparator();
    menu->addAction("Quit", this, [this]() { quitting = true; if (api.loggedIn()) api.logout(); qApp->quit(); });
    tray->setContextMenu(menu);
    connect(tray, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason r) {
        if (r == QSystemTrayIcon::Trigger || r == QSystemTrayIcon::DoubleClick) {
            if (isVisible() && !isMinimized() && isActiveWindow()) hideToTray(); else restoreWindow();
        }
    });
    connect(tray, &QSystemTrayIcon::messageClicked, this, &MainWindow::restoreWindow);
    tray->show();
    if (windowIcon().isNull()) setWindowIcon(tray->icon());
}

bool MainWindow::trayActive() const { return tray && tray->isVisible() && ui->trayBox->isChecked(); }

void MainWindow::hideToTray() {
    hide();
    if (tray && !trayHintShown) {
        trayHintShown = true;
        tray->showMessage("EVOTE Chat", "Still running here. Click the icon (or use its menu) to open it again.",
                          QSystemTrayIcon::Information, 4000);
    }
}

void MainWindow::restoreWindow() {
    setWindowState((windowState() & ~Qt::WindowMinimized) | Qt::WindowActive);
    showNormal();
    raise();
    activateWindow();
}

void MainWindow::closeEvent(QCloseEvent *e) {
    if (!quitting && trayActive()) { e->ignore(); hideToTray(); return; }
    QWidget::closeEvent(e);
}

// Chat tab is only usable while connected. Connecting jumps to it; disconnecting goes back to Connect.
// While connected the Connect button is locked so you can't log in twice; the theme can still change.
void MainWindow::setConnectedUi(bool connected) {
    tabs->setTabEnabled(1, connected);
    tabs->setTabText(1, connected && !api.nick().isEmpty() ? "Chat - " + api.nick() : "Chat");
    if (tray) tray->setToolTip(connected ? "EVOTE Chat - " + api.nick() : "EVOTE Chat");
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
    ++viewGen;
    api.logout();
    messageView->clear(); channelList->clear(); userList->clear();
    setConnectedUi(false);
}

void MainWindow::refreshChannels() {
    QJsonObject st = api.state();
    if (st.contains("error")) { setStatus(st.value("error").toString()); return; }
    applyState(st);
}

void MainWindow::applyState(const QJsonObject &st) {
    // unread counts per PM nick (the server only lists PMs that have unread messages)
    QMap<QString, int> unread;
    for (const QJsonValue &p : st.value("unread_pms").toArray()) {
        QJsonObject pm = p.toObject();
        unread[pm.value("nick").toString()] = pm.value("cnt").toInt();
        pmTabs.insert(pm.value("nick").toString());   // a new PM opens a tab and keeps it
    }
    // new private message while the window is hidden / not in front -> tray notification
    if (tray && (!isVisible() || isMinimized() || !isActiveWindow())) {
        for (auto it = unread.constBegin(); it != unread.constEnd(); ++it)
            if (it.value() > lastUnread.value(it.key(), 0))
                tray->showMessage("Private message from " + it.key(),
                                  QString("%1 unread - click to open").arg(it.value()), QSystemTrayIcon::Information, 5000);
    }
    lastUnread = unread;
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
    ++viewGen;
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
        qint64 mid = m.value("id").toVariant().toLongLong();
        if (mid > 0 && mid <= lastId.value(active, 0)) continue;   // already shown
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

// Background refresh, every 2 s (10 s while minimized). Fully asynchronous: it never runs a nested
// event loop, so it can't get in the way of window events (minimize/restore on macOS) or clicks.
// channel_time (cheap) -> messages only if something is new -> state (channel list / PM badges).
// Replies that arrive after you switched channel, disconnected, or while an action runs are dropped;
// the next refresh picks them up again (appendMessages skips anything already shown).
void MainWindow::doPoll() {
    if (busy || pollInFlight || !api.loggedIn()) return;
    pollInFlight = true;
    const QString ch = active;
    const quint64 gen = viewGen;
    const qint64 since = lastId.value(ch, 0);
    auto valid = [this, gen]() { return !busy && gen == viewGen && api.loggedIn(); };
    auto fetchState = [this, valid]() {
        api.postAsync("state", {}, [this, valid](const QJsonObject &st) {
            pollInFlight = false;
            if (valid() && !st.contains("error")) applyState(st);
        });
    };
    auto fetchMessages = [this, ch, since, valid, fetchState]() {
        api.postAsync("messages", {{"channel", ch}, {"since", QString::number(since)}},
                      [this, valid, fetchState](const QJsonObject &m) {
            if (valid() && !m.contains("error")) appendMessages(m.value("messages").toArray());
            fetchState();
        });
    };
    if (ch.startsWith("@")) { fetchMessages(); return; }     // PMs have no channel_time
    api.postAsync("channel_time", {{"channel", ch}}, [since, valid, fetchMessages, fetchState](const QJsonObject &ct) {
        if (valid() && !ct.contains("error") && ct.value("last_id").toVariant().toLongLong() > since) fetchMessages();
        else fetchState();
    });
}

// macOS: refresh slowly while minimized, and catch up straight away when the window comes back.
void MainWindow::changeEvent(QEvent *e) {
    // "minimize to tray": instead of the normal minimize, hide the window behind the tray icon.
    // (Deferred so the window manager finishes the state change first.)
    if (e->type() == QEvent::WindowStateChange && isMinimized() && trayActive())
        QTimer::singleShot(0, this, [this]() { if (isMinimized()) hideToTray(); });
    if (e->type() == QEvent::WindowStateChange && pollTimer && pollTimer->isActive()) {
        if (isMinimized()) pollTimer->setInterval(10000);
        else if (pollTimer->interval() != 2000) { pollTimer->setInterval(2000); QTimer::singleShot(0, this, &MainWindow::doPoll); }
    }
    QWidget::changeEvent(e);
}

void MainWindow::onSend() {
    if (busy) return;                         // don't re-enter while a blocking API call is running
    QScopedValueRollback<bool> guard(busy, true);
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
    if (busy) return;                         // don't re-enter while a blocking API call is running
    QScopedValueRollback<bool> guard(busy, true);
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
    if (busy) return;                         // don't re-enter while a blocking API call is running
    QScopedValueRollback<bool> guard(busy, true);
    QString name = channelList->currentItem()->text();
    if (name.startsWith("@")) {              // PM item "@nick (n)" -> "@pm_nick"
        QString nick = name.mid(1).section(' ', 0, 0);
        switchTo("@pm_" + nick);
    } else {
        switchTo(name);
    }
}

void MainWindow::onAwayToggled(bool on) {
    if (busy) return;
    QScopedValueRollback<bool> guard(busy, true);
    QJsonObject r = api.setAway(on);
    setStatus(r.contains("error") ? r.value("error").toString() : (on ? "You are marked away." : ""));
}

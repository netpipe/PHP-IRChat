#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "botengine.h"
#include <QPlainTextEdit>
#include <QTextCursor>
#include <QTextStream>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QHostInfo>
#include <QHostAddress>
#include <QUrl>
#include <memory>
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
#include <QElapsedTimer>
#include <QMessageBox>
#include <QInputDialog>
#include <QProcess>
#include <QKeyEvent>
#include <QColor>
#include <QFont>
#include <QListWidgetItem>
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
    ui->joinDefaultBox->setChecked(s.value("joinDefault", true).toBool());

    scanThemes();
    setupTray();
    setupBot();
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
    input->installEventFilter(this);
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

#include <qdiriterator.h>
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
      QStringList validPaths;

      for (const QString &dir : themeDirs()) {
          // Use QDirIterator to scan subdirectories
          QDirIterator it(dir, QStringList() << "*.qss", QDir::Files | QDir::Readable, QDirIterator::Subdirectories);
          while (it.hasNext()) {
              it.next();
              QString path = it.filePath();
              if (!seen.contains(path)) {
                  seen << path;
                  validPaths << path;
              }
          }
      }

      // Sort the paths alphabetically to match your original QDir::Name behavior
      validPaths.sort();

      for (const QString &path : validPaths) {
          box->addItem(QFileInfo(path).completeBaseName(), path);
      }

      if (!current.isEmpty() && !seen.contains(QFileInfo(current).absoluteFilePath()) && QFileInfo::exists(current)) {
          box->addItem(QFileInfo(current).completeBaseName() + " (custom)", QFileInfo(current).absoluteFilePath());
      }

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
// Autojoin entries: "#chan" or "#chan:password" (the password is remembered for that channel)
QStringList MainWindow::autojoinChannels() const {
    QStringList out;
    for (QString c : autojoinEdit->text().split(QRegExp("[,\\s]+"), QString::SkipEmptyParts)) {
        c = c.trimmed();
        QString pw;
        const int colon = c.indexOf(':');
        if (colon > 0) { pw = c.mid(colon + 1); c = c.left(colon); }
        c = c.toLower();
        if (!c.startsWith("#")) c.prepend("#");
        if (!pw.isEmpty()) const_cast<MainWindow *>(this)->chanKeys[c] = pw;
        if (c.length() > 1 && !out.contains(c)) out << c;
    }
    return out.mid(0, 10);   // stay well under the server's flood limit
}

QString MainWindow::joinCommand(const QString &channel) const {
    const QString pw = chanKeys.value(channel.toLower());
    return "/join " + channel + (pw.isEmpty() ? QString() : " " + pw);
}

// The message of the day must be accepted on this server: "I agree" or "Leave".
bool MainWindow::askMotd(const QString &text) {
    if (motdOpen) return false;
    motdOpen = true;
    QMessageBox box(this);
    box.setWindowTitle("Message of the day");
    box.setIcon(QMessageBox::Information);
    box.setText(text.toHtmlEscaped().replace("\n", "<br>"));
    box.setTextFormat(Qt::RichText);
    QPushButton *agree = box.addButton("I agree", QMessageBox::AcceptRole);
    box.addButton("Leave", QMessageBox::RejectRole);
    box.setDefaultButton(agree);
    box.exec();
    motdOpen = false;
    const bool ok = box.clickedButton() == agree;
    if (ok) api.post("accept_motd", {});
    return ok;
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
    if (api.loggedIn() && pollTimer && pollTimer->isActive()) { reconnect(); return; }   // "Reconnect now"
    QString url = serverEdit->text().trimmed(), nick = nickEdit->text().trimmed();
    if (url.isEmpty() || nick.isEmpty()) { loginError->setText("Enter a server URL and a nickname."); return; }
    api.setServer(url);
    QString err;
    if (!api.login(nick, err, ui->joinDefaultBox->isChecked())) {
        if (err.contains("in use"))
            err += " - if that's you from a connection that just dropped, the server frees the nick within 60 seconds; try again in a minute.";
        loginError->setText(err);
        return;
    }
    if (api.lastLogin.value("motd_pending").toBool() && !askMotd(api.lastLogin.value("motd").toString())) {
        api.logout();                                   // "Leave"
        loginError->setText("You need to accept the message of the day to chat on this server.");
        return;
    }
    QSettings s; s.setValue("server", url); s.setValue("nick", nick); s.setValue("autojoin", autojoinEdit->text().trimmed());
    s.setValue("joinDefault", ui->joinDefaultBox->isChecked());
    lastId.clear();
    pmTabs.clear();
    active = "#lobby";
    setConnectedUi(true);       // enables the Chat tab and jumps to it
    // autojoin: /join each listed channel, then open the first one that worked
    QString first, failed;
    for (const QString &ch : autojoinChannels()) {
        QJsonObject r = api.send(joinCommand(ch));
        if (r.contains("error")) { failed += (failed.isEmpty() ? "" : ", ") + ch + " (" + r.value("error").toString() + ")"; continue; }
        if (first.isEmpty()) first = r.value("switch_channel").toString(ch);
    }
    refreshChannels();
    if (first.isEmpty())
        for (int i = 0; i < channelList->count() && first.isEmpty(); ++i)
            if (!channelList->item(i)->text().startsWith("@")) first = channelList->item(i)->text();
    switchTo(first);                 // "" = not in any channel yet
    const QString motd = api.lastLogin.value("motd").toString();
    if (!motd.isEmpty() && !api.lastLogin.value("motd_must_accept").toBool()) {
        const QStringList ml = motd.split('\n');
        for (int i = 0; i < ml.size(); ++i)
            messageView->append(QString("<span style='color:#4a9'>%1%2</span>").arg(i == 0 ? "* MOTD: " : "&nbsp;&nbsp;", ml[i].toHtmlEscaped()));
    }
    setStatus(failed.isEmpty() ? "" : "Could not autojoin: " + failed);
    if (!pollTimer) { pollTimer = new QTimer(this); connect(pollTimer, &QTimer::timeout, this, &MainWindow::doPoll); }
    pollTimer->start(2000);
    connLost = false; reconnecting = false; joinedChannels.clear();
    if (!lastOk) lastOk = new QElapsedTimer;
    lastOk->start();
    if (bot->running()) botFetchBaseline();
}

void MainWindow::doDisconnect() {
    if (pollTimer) pollTimer->stop();
    connLost = false; reconnecting = false; joinedChannels.clear();
    ++viewGen;
    api.logout();
    botBaseline = -1; botOutbox.clear(); botUnread.clear(); botSeen.clear(); botPmInFlight.clear();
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
    if (st.value("motd_pending").toBool() && !motdOpen) {
        const QString text = st.value("motd").toString();
        QTimer::singleShot(0, this, [this, text]() {     // outside the poll callback
            if (motdOpen || !api.loggedIn()) return;
            if (!askMotd(text)) doDisconnect();
        });
    }
    channelList->blockSignals(true);
    channelList->clear();
    for (const QJsonValue &c : st.value("channels").toArray())
        channelList->addItem(c.toObject().value("name").toString());
    // every open PM tab stays listed, read or not, with an unread badge when there is one
    QStringList nicks = pmTabs.values(); nicks.sort();
    for (const QString &nick : nicks) {
        int cnt = unread.value(nick, 0) + botUnread.value(nick, 0);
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
    if (channel.startsWith("@pm_")) botUnread.remove(channel.mid(4));
    if (channel.startsWith("@pm_")) pmTabs.insert(channel.mid(4));
    titleLabel->setText(channel.startsWith("@pm_") ? ("Private chat with " + channel.mid(4)) : channel);
    selectActiveRow();
    messageView->clear();
    userList->clear();
    if (channel.isEmpty()) {         // not in any channel (no default channel / none joined)
        titleLabel->setText("No channel");
        messageView->append("<span style='color:#888'>You're not in a channel. Type /join #name to join or create one, "
                            "or /list to see the channels.</span>");
        return;
    }
    api.setActive(channel);
    lastId[channel] = 0;
    // load history + users
    QJsonObject m = api.messages(channel, 0);
    if (!m.contains("error")) appendMessages(m.value("messages").toArray());
    if (!channel.startsWith("@")) {
        QJsonObject u = api.users(channel);
        if (!u.contains("error")) fillUsers(channel, u);
    }
}

// The nick list of the open channel. Also refreshed while you stay in the channel (see doPoll), so people
// who join, quit or time out appear / disappear without switching channels.
void MainWindow::fillUsers(const QString &channel, const QJsonObject &u) {
    const QString keep = userList->currentItem() ? userList->currentItem()->text() : QString();
    QStringList items;
    for (const QJsonValue &uv : u.value("users").toArray()) {
        QJsonObject uo = uv.toObject();
        QString prefix = uo.value("mode").toString() == "o" ? "@" : (uo.value("mode").toString() == "v" ? "+" : "");
        QString away = uo.value("away").toInt() == 1 ? " (away)" : "";
        items << prefix + uo.value("nick").toString() + away;
    }
    QStringList now;
    for (int i = 0; i < userList->count(); ++i) now << userList->item(i)->text();
    if (now != items) {                                   // only touch the widget when something changed
        userList->clear();
        for (const QString &t : items) {
            QListWidgetItem *it = new QListWidgetItem(t, userList);
            if (t.endsWith(" (away)")) {                  // away: grey + italic
                it->setForeground(QColor(140, 140, 150));
                QFont f = it->font(); f.setItalic(true); it->setFont(f);
                it->setToolTip("Away");
            }
        }
        for (int i = 0; i < userList->count(); ++i) if (userList->item(i)->text() == keep) userList->setCurrentRow(i);
    }
    QString topic = u.value("topic").toString();
    titleLabel->setText(topic.isEmpty() ? channel : channel + "  -  " + topic);
}

void MainWindow::appendMessages(const QJsonArray &msgs, bool live) {
    for (const QJsonValue &mv : msgs) {
        QJsonObject m = mv.toObject();
        if (live) botDeliver(active, m);
        qint64 mid = m.value("id").toVariant().toLongLong();
        if (mid > 0 && mid <= lastId.value(active, 0)) continue;   // already shown
        QString t = QDateTime::fromSecsSinceEpoch(m.value("timestamp").toVariant().toLongLong()).toString("HH:mm");
        QString nick = m.value("from_nick").toString();
        QString content = m.value("content").toString().toHtmlEscaped();
        QString type = m.value("msg_type").toString();
        QString line;
        if (type == "clear") { messageView->clear(); line = QString("<span style='color:#888'>[%1] %2</span>").arg(t, content); }
        else if (type == "system") { line = QString("<span style='color:#888'>[%1] %2</span>").arg(t, content); if (live) usersDirty = true; }
        else if (type == "action") line = QString("[%1] <i>* %2 %3</i>").arg(t, nick.toHtmlEscaped(), content);
        else line = QString("[%1] &lt;<b>%2</b>&gt; %3").arg(t, nick.toHtmlEscaped(), content);
        messageView->append(line);
        qint64 id = m.value("id").toVariant().toLongLong();
        if (id > lastId.value(active, 0)) lastId[active] = id;
    }
    messageView->verticalScrollBar()->setValue(messageView->verticalScrollBar()->maximum());
}

void MainWindow::fetchActive() {
    if (active.isEmpty()) return;
    // for a channel, check channel_time first (cheap) and only pull messages when there is something
    // new; for a PM there is no channel_time, so fetch directly since the last id we have.
    if (!active.startsWith("@")) {
        QJsonObject ct = api.channelTime(active);
        if (ct.contains("error") || ct.value("last_id").toVariant().toLongLong() <= lastId.value(active, 0)) return;
    }
    QJsonObject m = api.messages(active, lastId.value(active, 0));
    if (!m.contains("error")) appendMessages(m.value("messages").toArray(), true);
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
    auto fetchState = [this, valid, ch]() {
        api.postAsync("state", {}, [this, valid, ch](const QJsonObject &st) {
            pollInFlight = false;
            if (!pollReply(st)) return;
            if (connLost) { QTimer::singleShot(0, this, &MainWindow::reconnect); return; }   // back online: rejoin first
            if (valid() && !st.contains("error")) {
                applyState(st); botCheckPms(st);
                joinedChannels.clear();
                for (const QJsonValue &c : st.value("channels").toArray()) joinedChannels << c.toObject().value("name").toString();
            }
            // nick list: right after a join/quit/timeout/nick/kick message, and every 5th poll anyway
            if (valid() && !ch.isEmpty() && !ch.startsWith("@") && (usersDirty || ++usersPollCount >= 5)) {
                usersDirty = false; usersPollCount = 0;
                api.postAsync("users", {{"channel", ch}}, [this, valid, ch](const QJsonObject &u) {
                    if (valid() && !u.contains("error")) fillUsers(ch, u);
                });
            }
        });
    };
    auto fetchMessages = [this, ch, since, valid, fetchState]() {
        api.postAsync("messages", {{"channel", ch}, {"since", QString::number(since)}},
                      [this, valid, fetchState](const QJsonObject &m) {
            if (!pollReply(m)) { pollInFlight = false; return; }
            if (valid() && !m.contains("error")) appendMessages(m.value("messages").toArray(), true);
            fetchState();
        });
    };
    if (ch.isEmpty()) { fetchState(); return; }              // no channel: just the channel list / PMs
    if (ch.startsWith("@")) { fetchMessages(); return; }     // PMs have no channel_time
    api.postAsync("channel_time", {{"channel", ch}}, [this, since, valid, fetchMessages, fetchState](const QJsonObject &ct) {
        if (!pollReply(ct)) { pollInFlight = false; return; }
        if (valid() && !ct.contains("error") && ct.value("last_id").toVariant().toLongLong() > since) fetchMessages();
        else fetchState();
    });
}

// ---- connection watch -------------------------------------------------------------------
// Every background reply passes through here. No answer (network down, timeout, server down) marks the
// connection as lost; the 2-second refresh keeps trying. When answers come back - or after a gap of more
// than 45 s (computer asleep) - reconnect() rejoins the channels: after 60 s offline the server has
// timed us out and removed us from them. If it no longer knows our login, we log in again.
bool MainWindow::pollReply(const QJsonObject &r) {
    const QString e = r.value("error").toString();
    if (e.startsWith("Network error") || e.startsWith("Request timed out") || e.startsWith("Bad reply")) {
        if (!connLost) { connLost = true; updateConnUi(); }
        return false;
    }
    if (lastOk && lastOk->isValid() && lastOk->elapsed() > 45000) connLost = true;   // e.g. the computer was asleep
    if (lastOk) lastOk->restart();
    if (e == "Not logged in") {
        connLost = true;
        QTimer::singleShot(0, this, &MainWindow::reconnect);
        return false;
    }
    return true;
}

void MainWindow::updateConnUi() {
    if (!api.loggedIn()) return;
    tabs->setTabText(1, "Chat - " + api.nick() + (connLost ? " (offline)" : ""));
    ui->connectBtn->setEnabled(connLost);
    ui->connectBtn->setText(connLost ? "Reconnect now" : "Connected");
    if (connLost) setStatus(reconnecting ? "Reconnecting..." : "Connection lost - reconnecting automatically...");
}

void MainWindow::reconnect() {
    if (reconnecting || !api.loggedIn() || !pollTimer || !pollTimer->isActive()) return;
    reconnecting = true;
    updateConnUi();
    const QStringList want = !joinedChannels.isEmpty() ? joinedChannels
                           : ((active.isEmpty() || active.startsWith("@")) ? QStringList() : QStringList{active});
    // step 3: rejoin what's missing, one /join at a time, then refresh everything
    auto rejoin = std::make_shared<std::function<void(QStringList, QStringList)>>();
    *rejoin = [this, rejoin](QStringList todo, QStringList done) {
        if (todo.isEmpty()) {
            api.postAsync("set_active", {{"channel", active}}, [this, done](const QJsonObject &) {
                api.postAsync("state", {}, [this, done](const QJsonObject &st) {
                    reconnecting = false;
                    if (st.contains("error")) { updateConnUi(); return; }
                    connLost = false;
                    applyState(st);
                    joinedChannels.clear();
                    for (const QJsonValue &c : st.value("channels").toArray()) joinedChannels << c.toObject().value("name").toString();
                    usersDirty = true;
                    updateConnUi();
                    setStatus(done.isEmpty() ? "Reconnected." : "Reconnected - rejoined " + done.join(", ") + ".");
                    if (bot->running()) botLog("Reconnected to the server.");
                });
            });
            return;
        }
        const QString ch = todo.takeFirst();
        api.postAsync("send", {{"text", joinCommand(ch)}}, [rejoin, todo, done, ch](const QJsonObject &r) mutable {
            if (!r.contains("error")) done << ch;
            (*rejoin)(todo, done);
        });
    };
    // step 2: which of our channels are we still in?
    auto check = [this, want, rejoin](const QJsonObject &st) {
        QSet<QString> have;
        for (const QJsonValue &c : st.value("channels").toArray()) have.insert(c.toObject().value("name").toString());
        QStringList missing;
        for (const QString &ch : want) if (!have.contains(ch)) missing << ch;
        (*rejoin)(missing, QStringList());
    };
    // step 1: are we still logged in?
    api.postAsync("state", {}, [this, check](const QJsonObject &st) {
        const QString e = st.value("error").toString();
        if (e.startsWith("Network error") || e.startsWith("Request timed out") || e.startsWith("Bad reply")) {
            reconnecting = false; updateConnUi(); return;            // still offline: the refresh tries again
        }
        if (e == "Not logged in") {                                  // server forgot us: log in again, same nick
            api.loginAsync(api.nick().isEmpty() ? nickEdit->text().trimmed() : api.nick(), [this, check](bool ok, const QString &err) {
                if (!ok) { reconnecting = false; updateConnUi(); setStatus("Reconnecting: " + err + " - trying again..."); return; }
                api.postAsync("state", {}, [this, check](const QJsonObject &st2) {
                    if (st2.contains("error")) { reconnecting = false; updateConnUi(); return; }
                    check(st2);
                });
            }, ui->joinDefaultBox->isChecked());
            return;
        }
        check(st);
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
    if (active.isEmpty() && !text.trimmed().startsWith("/")) { setStatus("You're not in a channel - type /join #name first."); return; }
    input->clear();
    if (sentHistory.isEmpty() || sentHistory.last() != text) sentHistory << text;
    if (sentHistory.size() > 100) sentHistory.removeFirst();
    historyPos = sentHistory.size(); historyDraft.clear();
    QJsonObject r = api.send(text);
    if (r.value("motd_required").toBool()) {
        input->setText(text);
        if (askMotd(r.value("motd").toString())) setStatus("Thanks - you can chat now.");
        else doDisconnect();
        return;
    }
    if (r.contains("needs_password")) {               // channel password: ask, then try again
        const QString ch = r.value("needs_password").toString();
        bool ok = false;
        const QString pw = QInputDialog::getText(this, "Channel password", ch + " needs a password:", QLineEdit::Password, QString(), &ok);
        if (!ok || pw.isEmpty()) { setStatus("Not joined: " + ch + " needs a password."); return; }
        r = api.send("/join " + ch + " " + pw);
        if (r.contains("error")) { setStatus("Error: " + r.value("error").toString()); return; }
        chanKeys[ch] = pw;
    } else if (r.contains("error")) { setStatus("Error: " + r.value("error").toString()); input->setText(text); return; }
    // what you type yourself (not /commands, not the bot's own messages) also goes to your bot
    if (bot && bot->running() && ui->botSelfBox->isChecked() && !text.trimmed().startsWith("/") && !active.isEmpty())
        bot->deliver(active.startsWith("@pm_") ? "@" + active.mid(4) : active, api.nick(), text, active);
    {   // "/join #chan password" typed by hand: remember it (reconnect / rejoin)
        const QStringList w = text.trimmed().split(QRegExp("\\s+"));
        if (w.size() >= 3 && w[0].toLower() == "/join") chanKeys[(w[1].startsWith('#') ? w[1] : "#" + w[1]).toLower()] = w.mid(2).join(' ');
    }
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
    refreshUsersNow();
}

// reload the nick list of the open channel now (after your own away change)
void MainWindow::refreshUsersNow() {
    if (!api.loggedIn() || active.isEmpty() || active.startsWith("@")) return;
    const QString ch = active; const quint64 gen = viewGen;
    api.postAsync("users", {{"channel", ch}}, [this, ch, gen](const QJsonObject &u) {
        if (gen == viewGen && !busy && !u.contains("error")) fillUsers(ch, u);
    });
}

// =====================================================================================
// Bot (miniPython). The script runs on this thread with a step limit, so it can't hang
// the window; send()/set_away() just queue work here, and the queue goes out over the
// async API at most one message per 1.1 s (under the server's flood limit).
// =====================================================================================

void MainWindow::setupBot() {
    bot = new BotEngine(this);
    bot->nickFn = [this]() { return api.nick(); };
    bot->channelFn = [this]() { return active; };
    bot->awayFn = [this]() { return awayBox->isChecked(); };
    connect(bot, &BotEngine::output, this, [this](const QString &l, bool e) { botLog(l, e); });
    connect(bot, &BotEngine::sendRequested, this, [this](const QString &target, const QString &text) {
        if (botOutbox.size() >= 20) { botLog("Too many queued bot messages, dropped: " + text.left(60), true); return; }
        botOutbox.append(qMakePair(target, text));
        if (!botSendTimer->isActive()) { botSendTimer->start(); QTimer::singleShot(0, this, &MainWindow::botSendNext); }
    });
    connect(bot, &BotEngine::awayRequested, this, [this](bool on) {
        bool was = awayBox->blockSignals(true); awayBox->setChecked(on); awayBox->blockSignals(was);
        if (!api.loggedIn()) return;
        api.postAsync("set_away", {{"away", on ? "1" : "0"}}, [this, on](const QJsonObject &r) {
            if (r.contains("error")) botLog("set_away failed: " + r.value("error").toString(), true);
            else { botLog(on ? "Away: on" : "Away: off"); setStatus(on ? "You are marked away (by the bot)." : ""); refreshUsersNow(); }
        });
    });
    botNet = new QNetworkAccessManager(this);
    bot->fetchFn = [this](const QString &url, const QString &handler, const QString &reply, QString &err) { return botFetch(url, handler, reply, err); };
    bot->runFn = [this](const QString &cmd, const QString &handler, const QString &reply, QString &err) { return botRun(cmd, handler, reply, err); };
    ui->botAllowCmdBox->setChecked(QSettings().value("botAllowCmd", false).toBool());
    ui->botSelfBox->setChecked(QSettings().value("botSelf", true).toBool());
    connect(ui->botSelfBox, &QCheckBox::toggled, this, [](bool on) { QSettings().setValue("botSelf", on); });
    ui->botCmdAllowEdit->setText(QSettings().value("botCmdAllow").toString());
    connect(ui->botCmdAllowEdit, &QLineEdit::textChanged, this, [](const QString &t) { QSettings().setValue("botCmdAllow", t); });
    connect(ui->botAllowCmdBox, &QCheckBox::toggled, this, [](bool on) { QSettings().setValue("botAllowCmd", on); });
    ui->botAllowLocalBox->setChecked(QSettings().value("botAllowLocal", false).toBool());
    connect(ui->botAllowLocalBox, &QCheckBox::toggled, this, [](bool on) { QSettings().setValue("botAllowLocal", on); });
    botSendTimer = new QTimer(this);
    botSendTimer->setInterval(1100);
    connect(botSendTimer, &QTimer::timeout, this, &MainWindow::botSendNext);

    QSettings s;
    QString script = s.value("botScript").toString();
    if (script.trimmed().isEmpty()) {
        QFile f(":/bots/help_bot.py");
        if (f.open(QFile::ReadOnly)) script = QString::fromUtf8(f.readAll());
    }
    ui->botEditor->setPlainText(script);
    QFontMetrics fm(ui->botEditor->font());
    ui->botEditor->setTabStopDistance(4 * fm.horizontalAdvance(' '));
    ui->botSplitter->setSizes({400, 160});

    connect(ui->botEditor, &QPlainTextEdit::textChanged, this, [this]() {
        QSettings().setValue("botScript", ui->botEditor->toPlainText());
    });
    connect(ui->botEnableBox, &QCheckBox::toggled, this, [this](bool on) {
        QSettings().setValue("botEnabled", on);
        if (on) startBot(); else stopBot("Bot stopped.");
    });
    connect(ui->botReloadBtn, &QPushButton::clicked, this, [this]() {
        if (ui->botEnableBox->isChecked()) startBot();
        else botLog("Saved. Tick \"Enable bot\" to run it.");
    });
    connect(ui->botExampleBtn, &QPushButton::clicked, this, [this]() {
        QFile f(":/bots/help_bot.py");
        if (!f.open(QFile::ReadOnly)) return;
        QTextCursor c(ui->botEditor->document());          // via a cursor, so Ctrl+Z brings your script back
        c.select(QTextCursor::Document);
        c.insertText(QString::fromUtf8(f.readAll()));
        botLog("Example !help bot loaded into the editor (Ctrl+Z undoes). Press Reload to run it.");
    });
    connect(ui->botOpenBtn, &QPushButton::clicked, this, [this]() {
        QString fn = QFileDialog::getOpenFileName(this, "Open bot script", QSettings().value("botDir").toString(),
                                                  "Python scripts (*.py);;All files (*)");
        if (fn.isEmpty()) return;
        QFile f(fn);
        if (!f.open(QFile::ReadOnly)) { botLog("Could not read " + fn, true); return; }
        QSettings().setValue("botDir", QFileInfo(fn).absolutePath());
        QTextCursor c(ui->botEditor->document());
        c.select(QTextCursor::Document);
        c.insertText(QString::fromUtf8(f.readAll()));
        botLog("Opened " + fn + (ui->botEnableBox->isChecked() ? " - press Reload to run it." : ""));
    });
    connect(ui->botSaveBtn, &QPushButton::clicked, this, [this]() {
        QString fn = QFileDialog::getSaveFileName(this, "Save bot script", QSettings().value("botDir").toString(),
                                                  "Python scripts (*.py)");
        if (fn.isEmpty()) return;
        if (!fn.endsWith(".py")) fn += ".py";
        QFile f(fn);
        if (!f.open(QFile::WriteOnly | QFile::Truncate)) { botLog("Could not write " + fn, true); return; }
        f.write(ui->botEditor->toPlainText().toUtf8());
        QSettings().setValue("botDir", QFileInfo(fn).absolutePath());
        botLog("Saved " + fn);
    });

    if (s.value("botEnabled", false).toBool()) ui->botEnableBox->setChecked(true);   // starts it
}

void MainWindow::botLog(const QString &line, bool error) {
    QString t = QDateTime::currentDateTime().toString("HH:mm:ss");
    ui->botConsole->appendHtml(QString("<span style='color:%1'>[%2] %3</span>")
                               .arg(error ? "#e06c75" : "#98a1b0", t, line.toHtmlEscaped()));
}

void MainWindow::startBot() {
    ++botGen;                 // downloads started by the previous script are dropped when they finish
    bot->stop();
    botOutbox.clear(); botSeen.clear(); botPmInFlight.clear(); botBaseline = -1;
    if (!bot->start(ui->botEditor->toPlainText())) {
        bool was = ui->botEnableBox->blockSignals(true);
        ui->botEnableBox->setChecked(false);
        ui->botEnableBox->blockSignals(was);
        QSettings().setValue("botEnabled", false);
        ui->botStatusLabel->setText("Error - see the console below");
        return;
    }
    ui->botStatusLabel->setText(bot->hasHandler() ? "Running"
                                                  : "Running - but no on_message() defined, so it won't see messages");
    botLog("Bot started.");
    if (api.loggedIn()) botFetchBaseline();
    else botLog("Not connected yet - the bot starts listening when you connect.");
}

void MainWindow::stopBot(const QString &why) {
    ++botGen;
    bot->stop();
    botOutbox.clear(); botSendTimer->stop(); botBaseline = -1;
    ui->botStatusLabel->setText("Stopped");
    if (!why.isEmpty()) botLog(why);
}

// The bot only answers messages that arrive after it started: ask the server for the newest
// message id right now and ignore everything up to it.
void MainWindow::botFetchBaseline() {
    botBaseline = -1;
    api.postAsync("state", {}, [this](const QJsonObject &st) {
        if (!bot->running() || !api.loggedIn()) return;
        if (st.contains("max_id")) {
            botBaseline = st.value("max_id").toVariant().toLongLong();
            botPmSupport = true;
        } else {
            qint64 m = 0;
            for (qint64 v : lastId) m = qMax(m, v);
            botBaseline = m;
            botPmSupport = false;
            botLog("This server's index.php is the older one: the bot works in the channel you're viewing, "
                   "but answering private messages needs the updated index.php.", true);
        }
        botLog(QString("Listening for new messages as %1.").arg(api.nick()));
    });
}

void MainWindow::botDeliver(const QString &chanKey, const QJsonObject &m) {
    if (!bot || !bot->running() || botBaseline < 0) return;
    qint64 id = m.value("id").toVariant().toLongLong();
    if (id <= botBaseline || id <= botSeen.value(chanKey, 0)) return;
    botSeen[chanKey] = id;
    QString type = m.value("msg_type").toString();
    if (type != "msg" && type != "pm") return;                       // not system lines or /me actions
    QString from = m.value("from_nick").toString();
    if (from.isEmpty() || from.compare(api.nick(), Qt::CaseInsensitive) == 0) return;   // never its own
    QString chanArg = chanKey.startsWith("@pm_") ? "@" + chanKey.mid(4) : chanKey;
    bot->deliver(chanArg, from, m.value("content").toString(), chanKey);
}

// Private messages in conversations you don't have open: fetch the new ones for the bot.
// The server then counts them as read, so they're kept as an unread badge here instead.
void MainWindow::botCheckPms(const QJsonObject &st) {
    if (!bot->running() || !botPmSupport || botBaseline < 0) return;
    for (const QJsonValue &p : st.value("unread_pms").toArray()) {
        QJsonObject pm = p.toObject();
        QString nick = pm.value("nick").toString();
        QString key = "@pm_" + nick;
        if (nick.isEmpty() || key == active) continue;                // the open one comes in with the normal refresh
        qint64 since = qMax(botSeen.value(key, 0), botBaseline);
        if (pm.value("max_id").toVariant().toLongLong() <= since || botPmInFlight.contains(nick)) continue;
        botPmInFlight.insert(nick);
        api.postAsync("messages", {{"channel", key}, {"since", QString::number(since)}}, [this, nick, key](const QJsonObject &r) {
            botPmInFlight.remove(nick);
            if (r.contains("error") || !bot->running()) return;
            int fresh = 0;
            for (const QJsonValue &mv : r.value("messages").toArray()) {
                QJsonObject m = mv.toObject();
                qint64 id = m.value("id").toVariant().toLongLong();
                if (id > qMax(botSeen.value(key, 0), botBaseline) && m.value("msg_type").toString() == "pm"
                    && m.value("from_nick").toString().compare(api.nick(), Qt::CaseInsensitive) != 0) ++fresh;
                botDeliver(key, m);
            }
            if (fresh && key != active) { botUnread[nick] += fresh; pmTabs.insert(nick); }
        });
    }
}

void MainWindow::botSendNext() {
    if (botOutbox.isEmpty()) { botSendTimer->stop(); return; }
    if (!api.loggedIn()) { botOutbox.clear(); botSendTimer->stop(); return; }
    QPair<QString, QString> item = botOutbox.takeFirst();
    const QString target = item.first, text = item.second;
    if (text.trimmed().isEmpty()) return;
    QJsonObject params{{"text", text}};
    if (botPmSupport) params.insert("channel", target);               // plain text, never a /command (server side)
    else {
        if (target != active) { botLog("Can't send to " + target + " with the older index.php (only to the channel you're viewing).", true); return; }
        if (text.trimmed().startsWith("/")) { botLog("Not sent (bot messages can't start with / on the older index.php): " + text.left(60), true); return; }
    }
    api.postAsync("send", params, [this, target](const QJsonObject &r) {
        if (r.contains("error")) botLog("Send to " + target + " failed: " + r.value("error").toString(), true);
    });
}

// ---- fetch(url, "handler") for bot scripts -------------------------------------------------------
// Non-blocking: the script gets a request id at once; when the download ends the client calls
// handler(url, status, text) (status = HTTP code, or 0 with the reason in text). Limits: http/https
// only, 10 s timeout, 256 KB, 4 at a time, 30 per minute, redirects are not followed. Addresses on
// this machine or the local network are refused unless "Allow local network" is ticked - otherwise
// people in the chat could make your bot probe your router or other machines at home.
static const int FETCH_TIMEOUT_MS = 10000;
static const int FETCH_MAX_BYTES = 256 * 1024;

bool MainWindow::isLocalAddress(const QHostAddress &in) {
    QHostAddress a = in;
    bool ok = false;
    quint32 v4 = a.toIPv4Address(&ok);                           // also unwraps ::ffff:a.b.c.d
    if (ok) a = QHostAddress(v4);
    if (a.isLoopback() || a.isNull()) return true;
    static const char *nets[] = { "0.0.0.0/8", "10.0.0.0/8", "100.64.0.0/10", "127.0.0.0/8", "169.254.0.0/16",
                                  "172.16.0.0/12", "192.168.0.0/16", "224.0.0.0/4", "255.255.255.255/32",
                                  "::/128", "::1/128", "fc00::/7", "fe80::/10", "ff00::/8" };
    for (const char *n : nets) {
        QPair<QHostAddress, int> net = QHostAddress::parseSubnet(QString::fromLatin1(n));
        if (a.protocol() == net.first.protocol() && a.isInSubnet(net)) return true;
    }
    return false;
}

int MainWindow::botFetch(const QString &url, const QString &handler, const QString &replyTarget, QString &err) {
    QUrl u(url.trimmed());
    if (!u.isValid() || (u.scheme() != "http" && u.scheme() != "https") || u.host().isEmpty()) { err = "fetch(): only http:// or https:// addresses"; return 0; }
    if (botFetchActive >= 4) { err = "fetch(): 4 downloads are already running - wait for them"; return 0; }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    while (!botFetchTimes.isEmpty() && botFetchTimes.first() < now - 60000) botFetchTimes.removeFirst();
    if (botFetchTimes.size() >= 30) { err = "fetch(): limit is 30 downloads per minute"; return 0; }
    botFetchTimes.append(now);
    const int id = ++botFetchSeq;
    const quint64 gen = botGen;
    const bool allowLocal = ui->botAllowLocalBox->isChecked();
    ++botFetchActive;
    botLog(QString("fetch #%1 %2").arg(id).arg(u.toDisplayString()));

    auto finish = [this, id, gen, handler, replyTarget, u](int status, const QString &text) {
        --botFetchActive;
        botLog(QString("fetch #%1 -> %2").arg(id).arg(status ? QString::number(status) : "failed: " + text), status == 0);
        if (gen == botGen) bot->callHandler(handler, u.toString(), status, text, replyTarget);
    };
    // Resolve first and check every address the name points to. Deferred to the event loop, so a
    // handler can never run while the script that called fetch() is still running.
    QTimer::singleShot(0, this, [this, u, allowLocal, finish]() {
    QHostInfo::lookupHost(u.host(), this, [this, u, allowLocal, finish](const QHostInfo &hi) {
        if (hi.error() != QHostInfo::NoError || hi.addresses().isEmpty()) { finish(0, "could not resolve " + u.host()); return; }
        if (!allowLocal) {
            for (const QHostAddress &a : hi.addresses())
                if (isLocalAddress(a)) { finish(0, "blocked: " + u.host() + " is on this machine or the local network (tick \"Allow local network\" in the Bot tab to allow it)"); return; }
        }
        QNetworkRequest req(u);
        req.setHeader(QNetworkRequest::UserAgentHeader, "EVOTE-Chat-Bot");
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        QNetworkReply *reply = botNet->get(req);
        auto body = std::make_shared<QByteArray>();
        auto tooBig = std::make_shared<bool>(false), timedOut = std::make_shared<bool>(false);
        connect(reply, &QNetworkReply::readyRead, reply, [reply, body, tooBig]() {
            body->append(reply->readAll());
            if (body->size() > FETCH_MAX_BYTES) { *tooBig = true; reply->abort(); }
        });
        QTimer::singleShot(FETCH_TIMEOUT_MS, reply, [reply, timedOut]() { if (reply->isRunning()) { *timedOut = true; reply->abort(); } });
        connect(reply, &QNetworkReply::finished, this, [reply, body, tooBig, timedOut, finish]() {
            if (!*tooBig && reply->bytesAvailable()) body->append(reply->readAll());
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (*tooBig) finish(0, QString("too large (over %1 KB)").arg(FETCH_MAX_BYTES / 1024));
            else if (*timedOut) finish(0, "timed out");
            else if (status == 0) finish(0, reply->errorString());
            else finish(status, QString::fromUtf8(*body));
            reply->deleteLater();
        });
    });
    });
    return id;
}


// ---- up / down arrow in the input box: go through what you sent before ----------------------
bool MainWindow::eventFilter(QObject *obj, QEvent *e) {
    if (obj == input && e->type() == QEvent::KeyPress) {
        QKeyEvent *k = static_cast<QKeyEvent *>(e);
        if ((k->key() == Qt::Key_Up || k->key() == Qt::Key_Down) && !sentHistory.isEmpty()) {
            if (historyPos >= sentHistory.size()) historyDraft = input->text();
            historyPos = k->key() == Qt::Key_Up ? qMax(0, historyPos - 1) : qMin(sentHistory.size(), historyPos + 1);
            input->setText(historyPos >= sentHistory.size() ? historyDraft : sentHistory[historyPos]);
            input->end(false);
            return true;
        }
    }
    return QWidget::eventFilter(obj, e);
}

// ---- run(cmd, handler) for bot scripts: a system command in the background ----------------------
// Only when "Allow system commands" is ticked. At most 2 at a time and 20 a minute, 60 s each, the first
// 64 KB of output (stdout + stderr). handler(cmd, exit_code, output); exit_code -1 = didn't start / timed out.
// "prog arg 'two words' \"x y\"" -> [prog, arg, two words, x y]  (no shell, no variables, no ; | &)
static QStringList splitArgs(const QString &cmd) {
    QStringList out; QString cur; QChar quote; bool any = false;
    for (QChar c : cmd) {
        if (!quote.isNull()) { if (c == quote) quote = QChar(); else cur += c; continue; }
        if (c == '\'' || c == '"') { quote = c; any = true; continue; }
        if (c.isSpace()) { if (any || !cur.isEmpty()) out << cur; cur.clear(); any = false; continue; }
        cur += c;
    }
    if (any || !cur.isEmpty()) out << cur;
    return out;
}

int MainWindow::botRun(const QString &cmd, const QString &handler, const QString &replyTarget, QString &err) {
    static const int RUN_TIMEOUT_MS = 60000, RUN_MAX_BYTES = 64 * 1024;
    if (!ui->botAllowCmdBox->isChecked()) { err = "run(): system commands are off - tick \"Allow system commands\" in the Bot tab"; return 0; }
    if (botRunActive >= 2) { err = "run(): 2 commands are already running - wait for them"; return 0; }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    while (!botRunTimes.isEmpty() && botRunTimes.first() < now - 60000) botRunTimes.removeFirst();
    if (botRunTimes.size() >= 20) { err = "run(): limit is 20 commands per minute"; return 0; }
    botRunTimes.append(now);
    const int id = ++botRunSeq;
    const quint64 gen = botGen;
    ++botRunActive;
    botLog(QString("run #%1 %2").arg(id).arg(cmd));
    auto finish = [this, id, gen, handler, replyTarget, cmd](int code, const QString &out) {
        --botRunActive;
        botLog(QString("run #%1 -> exit %2").arg(id).arg(code), code != 0);
        if (gen == botGen) bot->callHandler(handler, cmd, code, out, replyTarget);
    };
    // deferred, so the handler never runs while the script that called run() is still running
    // allowed-commands list: only those programs, started directly (no shell, arguments passed as they are)
    QStringList allowed = ui->botCmdAllowEdit->text().split(QRegExp("[,\\s]+"), QString::SkipEmptyParts);
    QStringList argv;
    if (!allowed.isEmpty()) {
        argv = splitArgs(cmd);
        if (argv.isEmpty() || !allowed.contains(argv.first())) {
            --botRunActive; botRunTimes.removeLast(); --botRunSeq;
            err = "run(): '" + (argv.isEmpty() ? cmd : argv.first()) + "' is not in the allowed commands (" + allowed.join(", ") + ")";
            return 0;
        }
    }
    QTimer::singleShot(0, this, [this, cmd, argv, finish]() {
        QProcess *p = new QProcess(this);
        p->setProcessChannelMode(QProcess::MergedChannels);
        auto out = std::make_shared<QByteArray>();
        auto truncated = std::make_shared<bool>(false), timedOut = std::make_shared<bool>(false), done = std::make_shared<bool>(false);
        connect(p, &QProcess::readyRead, p, [p, out, truncated]() {
            const QByteArray chunk = p->readAll();
            if (out->size() < RUN_MAX_BYTES) out->append(chunk.left(RUN_MAX_BYTES - out->size()));
            if (out->size() >= RUN_MAX_BYTES && !chunk.isEmpty()) *truncated = true;
        });
        auto end = [p, out, truncated, timedOut, done, finish](int code, const QString &why) {
            if (*done) return;
            *done = true;
            QString text = QString::fromUtf8(*out);
            if (*truncated) text += "\n[output cut at 64 KB]";
            if (!why.isEmpty()) text = why + (text.isEmpty() ? QString() : "\n" + text);
            finish(code, text);
            p->deleteLater();
        };
        connect(p, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                [p, timedOut, end](int code, QProcess::ExitStatus st) {
            if (*timedOut) end(-1, "timed out after 60 s");
            else end(st == QProcess::CrashExit ? -1 : code, st == QProcess::CrashExit ? "the command crashed" : QString());
        });
        connect(p, &QProcess::errorOccurred, this, [p, end](QProcess::ProcessError e) {
            if (e == QProcess::FailedToStart) end(-1, "could not start: " + p->errorString());
        });
        QTimer::singleShot(RUN_TIMEOUT_MS, p, [p, timedOut]() { if (p->state() != QProcess::NotRunning) { *timedOut = true; p->kill(); } });
        if (!argv.isEmpty()) p->start(argv.first(), argv.mid(1));     // allowed list: no shell
        else {
#ifdef Q_OS_WIN
            p->start("cmd.exe", {"/c", cmd});
#else
            p->start("/bin/sh", {"-c", cmd});
#endif
        }
    });
    return id;
}

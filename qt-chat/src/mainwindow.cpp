#include "mainwindow.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QTextEdit>
#include <QLabel>
#include <QCheckBox>
#include <QPushButton>
#include <QStackedWidget>
#include <QSplitter>
#include <QTimer>
#include <QJsonArray>
#include <QDateTime>
#include <QScrollBar>
#include <QSettings>
#include <QScopedValueRollback>

MainWindow::MainWindow(QWidget *parent) : QWidget(parent), api(this) {
    setWindowTitle("EVOTE Chat (Qt)");
    stack = new QStackedWidget;
    QVBoxLayout *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->addWidget(stack);
    buildLogin();
    buildChat();
    stack->setCurrentIndex(0);
    resize(900, 620);
}

void MainWindow::buildLogin() {
    QWidget *page = new QWidget;
    QVBoxLayout *v = new QVBoxLayout(page);
    v->addStretch(1);
    QWidget *box = new QWidget; box->setMaximumWidth(460);
    QFormLayout *f = new QFormLayout(box);
    QSettings s;
    serverEdit = new QLineEdit(s.value("server", "http://127.0.0.1:8000/index.php").toString());
    serverEdit->setObjectName("serverEdit");
    serverEdit->setPlaceholderText("http://your-site/chat/index.php");
    nickEdit = new QLineEdit(s.value("nick").toString());
    nickEdit->setObjectName("nickEdit");
    nickEdit->setPlaceholderText("your nickname");
    f->addRow("Server URL:", serverEdit);
    f->addRow("Nickname:", nickEdit);
    QPushButton *connectBtn = new QPushButton("Connect");
    connectBtn->setObjectName("connectBtn");
    f->addRow(connectBtn);
    loginError = new QLabel; loginError->setStyleSheet("color:#c0392b"); loginError->setWordWrap(true);
    f->addRow(loginError);
    f->addRow(new QLabel("Connects to a PHP-IRChat server through its HTTP API."));
    QHBoxLayout *center = new QHBoxLayout; center->addStretch(1); center->addWidget(box); center->addStretch(1);
    v->addLayout(center);
    v->addStretch(2);
    connect(connectBtn, &QPushButton::clicked, this, &MainWindow::doConnect);
    connect(nickEdit, &QLineEdit::returnPressed, this, &MainWindow::doConnect);
    stack->addWidget(page);
}

void MainWindow::buildChat() {
    QWidget *page = new QWidget;
    QVBoxLayout *v = new QVBoxLayout(page);

    QHBoxLayout *top = new QHBoxLayout;
    titleLabel = new QLabel("#lobby"); titleLabel->setStyleSheet("font-weight:bold; font-size:15px");
    awayBox = new QCheckBox("Away");
    QPushButton *disc = new QPushButton("Disconnect");
    top->addWidget(titleLabel, 1); top->addWidget(awayBox); top->addWidget(disc);
    v->addLayout(top);

    QSplitter *split = new QSplitter(Qt::Horizontal);
    channelList = new QListWidget; channelList->setObjectName("channelList"); channelList->setMaximumWidth(200);
    messageView = new QTextEdit; messageView->setReadOnly(true);
    messageView->setObjectName("messageView");
    messageView->setStyleSheet("font-family:monospace");
    userList = new QListWidget; userList->setObjectName("userList"); userList->setMaximumWidth(170);
    split->addWidget(channelList); split->addWidget(messageView); split->addWidget(userList);
    split->setStretchFactor(1, 1);
    v->addWidget(split, 1);

    QHBoxLayout *bottom = new QHBoxLayout;
    input = new QLineEdit; input->setPlaceholderText("Type a message, or /help for commands");
    input->setObjectName("input");
    QPushButton *sendBtn = new QPushButton("Send");
    bottom->addWidget(input, 1); bottom->addWidget(sendBtn);
    v->addLayout(bottom);

    statusLabel = new QLabel; statusLabel->setStyleSheet("color:#555");
    v->addWidget(statusLabel);

    connect(sendBtn, &QPushButton::clicked, this, &MainWindow::onSend);
    connect(input, &QLineEdit::returnPressed, this, &MainWindow::onSend);
    connect(channelList, &QListWidget::itemClicked, this, &MainWindow::onChannelClicked);
    connect(userList, &QListWidget::itemDoubleClicked, this, &MainWindow::onUserDoubleClicked);
    connect(awayBox, &QCheckBox::toggled, this, &MainWindow::onAwayToggled);
    connect(disc, &QPushButton::clicked, this, &MainWindow::doDisconnect);
    stack->addWidget(page);
}

void MainWindow::setStatus(const QString &s) { if (statusLabel) statusLabel->setText(s); }

void MainWindow::doConnect() {
    QString url = serverEdit->text().trimmed(), nick = nickEdit->text().trimmed();
    if (url.isEmpty() || nick.isEmpty()) { loginError->setText("Enter a server URL and a nickname."); return; }
    api.setServer(url);
    QString err;
    if (!api.login(nick, err)) { loginError->setText(err); return; }
    QSettings s; s.setValue("server", url); s.setValue("nick", nick);
    lastId.clear();
    active = "#lobby";
    stack->setCurrentIndex(1);
    refreshChannels();
    switchTo("#lobby");
    if (!pollTimer) { pollTimer = new QTimer(this); connect(pollTimer, &QTimer::timeout, this, &MainWindow::doPoll); }
    pollTimer->start(2000);
}

void MainWindow::doDisconnect() {
    if (pollTimer) pollTimer->stop();
    api.logout();
    messageView->clear(); channelList->clear(); userList->clear();
    stack->setCurrentIndex(0);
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
    // keep the current conversation highlighted after the rebuild
    QString want = active.startsWith("@pm_") ? ("@" + active.mid(4)) : active;
    for (int i = 0; i < channelList->count(); ++i) {
        QString t = channelList->item(i)->text();
        if (t == want || t.startsWith(want + " ")) { channelList->setCurrentRow(i); break; }
    }
    channelList->blockSignals(false);
}

void MainWindow::switchTo(const QString &channel) {
    active = channel;
    if (channel.startsWith("@pm_")) pmTabs.insert(channel.mid(4));
    titleLabel->setText(channel.startsWith("@pm_") ? ("Private chat with " + channel.mid(4)) : channel);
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

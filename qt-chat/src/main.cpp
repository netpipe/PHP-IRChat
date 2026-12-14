#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include "mainwindow.h"

// Stylesheet order: "--qss file.qss" on the command line, else the theme chosen in the Theme dropdown /
// "Load style..." (remembered; "System default" = none), else style.qss next to the program.
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QApplication::setOrganizationName("EVOTE");
    QApplication::setApplicationName("EVOTE Chat");

    QString qss;
    const QStringList args = app.arguments();
    int i = args.indexOf("--qss");
    if (i >= 0 && i + 1 < args.size()) qss = args.at(i + 1);
    QSettings s;
    if (qss.isEmpty() && s.contains("stylesheet")) {
        qss = s.value("stylesheet").toString();          // empty = "System default" was chosen
        if (qss.isEmpty()) qss = "-";
    }
    if (qss.isEmpty() || (qss != "-" && !QFileInfo::exists(qss)))
        qss = QDir(QApplication::applicationDirPath()).filePath("style.qss");
    if (qss != "-" && QFileInfo::exists(qss)) MainWindow::loadStyleSheet(qss);

    MainWindow w; w.show();
#ifdef Q_OS_MACOS
    // Clicking the Dock icon (or switching back to the app) brings a minimized or tray-hidden window back.
    QObject::connect(&app, &QGuiApplication::applicationStateChanged, &w, [&w](Qt::ApplicationState st) {
        if (st == Qt::ApplicationActive && (w.isMinimized() || !w.isVisible())) w.restoreWindow();
    });
#endif
    return app.exec();
}

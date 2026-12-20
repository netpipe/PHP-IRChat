#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QFont>
#include <QFontDatabase>
#include <QSplashScreen>
#include <QTimer>
#include "mainwindow.h"

/* Extra scripts (Egyptian hieroglyphs ...): many systems have no font for them, so Qt drew squares
   where the web chat shows the characters. The app ships Noto Sans Egyptian Hieroglyphs (SIL OFL, see
   fonts/OFL.txt) and also loads every .ttf/.otf from a "fonts" folder next to the program (on macOS also
   Contents/Resources/fonts), so more scripts can be added without rebuilding. The loaded families become
   fallbacks for the fonts the app uses, so any missing character is taken from them. */
static void loadExtraFonts() {
    QStringList files = QDir(":/fonts").entryList(QStringList() << "*.ttf" << "*.otf", QDir::Files);
    for (QString &f : files) f = ":/fonts/" + f;
    const QString appDir = QApplication::applicationDirPath();
    for (const QString &dir : {appDir + "/fonts", appDir + "/../Resources/fonts"})
        for (const QFileInfo &fi : QDir(dir).entryInfoList(QStringList() << "*.ttf" << "*.otf" << "*.ttc", QDir::Files))
            files << fi.absoluteFilePath();
    QStringList families;
    for (const QString &f : files) {
        const int id = QFontDatabase::addApplicationFont(f);
        if (id < 0) continue;
        for (const QString &fam : QFontDatabase::applicationFontFamilies(id))
            if (!families.contains(fam)) families << fam;
    }
    if (families.isEmpty()) return;
    // fallback for the families in use (the system UI font, the generic names and the themes' monospace)
    QStringList used = { QApplication::font().family(), QFontDatabase::systemFont(QFontDatabase::GeneralFont).family(),
                         QFontDatabase::systemFont(QFontDatabase::FixedFont).family(),
                         "Sans Serif", "sans-serif", "Serif", "serif", "monospace", "Monospace", "Helvetica", "Arial",
                         ".AppleSystemUIFont", "Helvetica Neue", "Menlo", "Segoe UI", "MS Shell Dlg 2", "Consolas" };
    used.removeDuplicates();
    for (const QString &u : used) {
        QStringList subs = QFont::substitutes(u);
        for (const QString &fam : families) if (!subs.contains(fam)) subs << fam;
        QFont::insertSubstitutions(u, subs);
    }
}

// Stylesheet order: "--qss file.qss" on the command line, else the theme chosen in the Theme dropdown /
// "Load style..." (remembered; "System default" = none), else style.qss next to the program.
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QApplication::setOrganizationName("EVOTE");
    QApplication::setApplicationName("EVOTE Chat");
    loadExtraFonts();                                     // before any widget is created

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

    // splash: logo.png next to the program (on macOS also Contents/Resources); skipped if there is none
    QSplashScreen *splash = nullptr;
    for (const QString &p : {QApplication::applicationDirPath() + "/logo.png", QApplication::applicationDirPath() + "/../Resources/logo.png"}) {
        QPixmap pixmap(p);
        if (pixmap.isNull()) continue;
        pixmap.setDevicePixelRatio(qApp->devicePixelRatio());
        splash = new QSplashScreen(pixmap);
        splash->show();
        splash->showMessage("Loading...", Qt::AlignBottom | Qt::AlignHCenter, Qt::white);
        QTimer::singleShot(2000, splash, &QWidget::close);   // fallback
        app.processEvents();
        break;
    }

    MainWindow w; w.show();
    if (splash) { splash->finish(&w); splash->deleteLater(); }   // goes away as soon as the window is up
#ifdef Q_OS_MACOS
    // Clicking the Dock icon (or switching back to the app) brings a minimized or tray-hidden window back.
    QObject::connect(&app, &QGuiApplication::applicationStateChanged, &w, [&w](Qt::ApplicationState st) {
        if (st == Qt::ApplicationActive && (w.isMinimized() || !w.isVisible())) w.restoreWindow();
    });
#endif
    return app.exec();
}

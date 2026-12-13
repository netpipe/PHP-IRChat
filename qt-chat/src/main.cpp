#include <QApplication>
#include "mainwindow.h"
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QApplication::setOrganizationName("EVOTE");
    QApplication::setApplicationName("EVOTE Chat");
    MainWindow w; w.show();
    return app.exec();
}

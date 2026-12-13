QT += core gui widgets network
CONFIG += c++14
TARGET = evote-chat
SOURCES += src/main.cpp src/chatapi.cpp src/mainwindow.cpp
HEADERS += src/chatapi.h src/mainwindow.h
FORMS += src/mainwindow.ui

# copy the themes next to the program on a shadow build, so the Theme dropdown finds them
!equals(PWD, $$OUT_PWD) {
    QMAKE_POST_LINK += $$QMAKE_COPY_DIR $$shell_path($$PWD/styles) $$shell_path($$OUT_PWD)
}

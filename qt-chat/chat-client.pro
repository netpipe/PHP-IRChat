QT += core gui widgets network
CONFIG += c++14
TARGET = evote-chat
SOURCES += src/main.cpp src/chatapi.cpp src/mainwindow.cpp src/botengine.cpp src/minibot.c
HEADERS += src/chatapi.h src/mainwindow.h src/botengine.h src/minibot.h third_party/miniPython/miniPython.h
FORMS += src/mainwindow.ui
RESOURCES += bots/bots.qrc fonts/fonts.qrc   # fonts: Noto Sans Egyptian Hieroglyphs (OFL) for chars the system fonts lack
unix:LIBS += -lm   # miniPython (src/minibot.c) uses libm

# copy the themes next to the program on a shadow build, so the Theme dropdown finds them
!equals(PWD, $$OUT_PWD) {
    QMAKE_POST_LINK += $$QMAKE_COPY_DIR $$shell_path($$PWD/styles) $$shell_path($$OUT_PWD)
}

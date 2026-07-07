#include "backend.hpp"

#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    app.setApplicationName("lsfg-cap control");

    // Socket path: first CLI arg, or a sensible default.
    QString sock = argc > 1 ? QString::fromUtf8(argv[1])
                            : QStringLiteral("/tmp/lsfg-cap.sock");

    Backend backend(sock);

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.rootContext()->setContextProperty("socketPath", sock);
    engine.loadFromModule("lsfgcapui", "Main");
    if (engine.rootObjects().isEmpty())
        return 1;
    return app.exec();
}

#pragma once

#include <QLocalSocket>
#include <QObject>
#include <QString>
#include <QTimer>

// Bridges the QML control panel to the lsfg-cap engine over its Unix control
// socket. Sends `set ...` commands when the user changes a control and parses
// the engine's periodic `stats {json}` lines into bindable properties.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool connected READ connected NOTIFY connectedChanged)
    Q_PROPERTY(double captureFps MEMBER m_captureFps NOTIFY statsChanged)
    Q_PROPERTY(double uniqueFps MEMBER m_uniqueFps NOTIFY statsChanged)
    Q_PROPERTY(double presentFps MEMBER m_presentFps NOTIFY statsChanged)
    Q_PROPERTY(double generatedFps MEMBER m_generatedFps NOTIFY statsChanged)
    Q_PROPERTY(double genShownFps MEMBER m_genShownFps NOTIFY statsChanged)
    Q_PROPERTY(double sourceFps MEMBER m_sourceFps NOTIFY statsChanged)
    Q_PROPERTY(double latencyMs MEMBER m_latencyMs NOTIFY statsChanged)
    Q_PROPERTY(bool dmabuf MEMBER m_dmabuf NOTIFY statsChanged)
    Q_PROPERTY(bool interpolating MEMBER m_interpolating NOTIFY statsChanged)
    Q_PROPERTY(QString pattern MEMBER m_pattern NOTIFY statsChanged)
    Q_PROPERTY(QString device MEMBER m_device NOTIFY statsChanged)
    Q_PROPERTY(int srcW MEMBER m_srcW NOTIFY statsChanged)
    Q_PROPERTY(int srcH MEMBER m_srcH NOTIFY statsChanged)
    Q_PROPERTY(int outW MEMBER m_outW NOTIFY statsChanged)
    Q_PROPERTY(int outH MEMBER m_outH NOTIFY statsChanged)

public:
    explicit Backend(QString socketPath, QObject* parent = nullptr);

    bool connected() const { return m_connected; }

    Q_INVOKABLE void setFg(bool on) { send(QString("set fg %1").arg(on ? 1 : 0)); }
    Q_INVOKABLE void setMultiplier(int m) { send(QString("set multiplier %1").arg(m)); }
    Q_INVOKABLE void setFlow(double f) { send(QString("set flow %1").arg(f, 0, 'f', 2)); }
    Q_INVOKABLE void setPresent(const QString& m) { send("set present " + m); }
    Q_INVOKABLE void setOverlay(bool b) { send(QString("set overlay %1").arg(b ? 1 : 0)); }
    Q_INVOKABLE void setFullscreen(bool b) { send(QString("set fullscreen %1").arg(b ? 1 : 0)); }
    Q_INVOKABLE void setSceneCut(int pct) { send(QString("set scenecut %1").arg(pct)); }
    Q_INVOKABLE void setDedup(int s) { send(QString("set dedup %1").arg(s)); }
    Q_INVOKABLE void setUpscale(bool b) { send(QString("set upscale %1").arg(b ? 1 : 0)); }
    Q_INVOKABLE void setA4kStrength(double v) { send(QString("set a4kstrength %1").arg(v, 0, 'f', 2)); }
    Q_INVOKABLE void setA4kSharpness(double v) { send(QString("set a4ksharpness %1").arg(v, 0, 'f', 2)); }
    Q_INVOKABLE void setOutSize(int w, int h) { send(QString("set outsize %1 %2").arg(w).arg(h)); }
    Q_INVOKABLE void quitEngine() { send("quit"); }

signals:
    void connectedChanged();
    void statsChanged();
    // Emitted once per connection with the engine's actual settings, so the
    // UI can initialise its controls instead of showing widget defaults.
    void stateSync(bool fg, int multiplier, double flow, QString present,
                   bool overlay, bool fullscreen, int scenecut, int dedup,
                   bool upscale, double a4kStrength, double a4kSharpness);

private slots:
    void onConnected();
    void onDisconnected();
    void onReadyRead();
    void tryConnect();

private:
    void send(const QString& cmd);
    void parseStats(const QString& json);
    void parseState(const QString& json);

    QLocalSocket m_socket;
    QTimer m_reconnect;
    QString m_path;
    QByteArray m_rx;
    bool m_connected = false;

    double m_captureFps = 0, m_uniqueFps = 0, m_presentFps = 0;
    double m_generatedFps = 0, m_genShownFps = 0;
    double m_sourceFps = 0, m_latencyMs = -1;
    bool m_dmabuf = false, m_interpolating = false;
    QString m_pattern = "-", m_device = "-";
    int m_srcW = 0, m_srcH = 0, m_outW = 0, m_outH = 0;
};

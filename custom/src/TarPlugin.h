#pragma once

#include <QtCore/QLoggingCategory>

#include "QGCCorePlugin.h"

class TarAssistant;
class TarBatteryGuard;
class TarFieldNetwork;
class TarHealth;
class TarRosbag;
class TarRouter;
class QQmlApplicationEngine;
class QQuickWindow;

Q_DECLARE_LOGGING_CATEGORY(TarPluginLog)

/// TAR custom build core plugin: stock QGC plus a built-in MAVLink router, a Claude chat sidebar,
/// hard-coded comm links to the TAR UAV and UGV (picked by the ground station's network) and
/// ROS bag recording and a vehicle health sidebar for both vehicles' companion computers, and a UGV
/// low-battery lockout.
class TarPlugin : public QGCCorePlugin
{
    Q_OBJECT
    Q_PROPERTY(QObject *batteryGuard READ batteryGuardObject CONSTANT)

public:
    explicit TarPlugin(QObject *parent = nullptr);

    static QGCCorePlugin *instance();

    void init() final;
    void cleanup() final;
    QQmlApplicationEngine *createQmlApplicationEngine(QObject *parent) final;
    void createRootWindow(QQmlApplicationEngine *qmlEngine) final;
    const QVariantList &toolBarIndicators() final;
    bool mavlinkOutgoingMessageAllowedThreadSafe(Vehicle *vehicle, const mavlink_message_t &message) final;

    TarRouter *router() const { return _router; }
    QObject *batteryGuardObject() const;

private:
    /// Creates a sidebar (qrc QML) on top of the main window's content item.
    static void _addPanel(QQmlApplicationEngine *engine, QQuickWindow *window, const QString &url);

    TarRouter *_router = nullptr;
    TarFieldNetwork *_network = nullptr;
    TarRosbag *_rosbag = nullptr;
    TarHealth *_health = nullptr;
    TarAssistant *_assistant = nullptr;
    TarBatteryGuard *_batteryGuard = nullptr;
};

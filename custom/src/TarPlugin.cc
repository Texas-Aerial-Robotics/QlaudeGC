#include "TarPlugin.h"

#include <QtCore/QApplicationStatic>
#include <QtCore/QTimer>
#include <QtQml/QQmlApplicationEngine>
#include <QtQml/QQmlComponent>
#include <QtQml/QQmlContext>
#include <QtQuick/QQuickItem>
#include <QtQuick/QQuickWindow>

#include "QGCLoggingCategory.h"
#include "TarAssistant.h"
#include "TarBatteryGuard.h"
#include "TarFieldNetwork.h"
#include "TarHealth.h"
#include "TarRosbag.h"
#include "TarRouter.h"

QGC_LOGGING_CATEGORY(TarPluginLog, "Custom.TarPlugin")

Q_APPLICATION_STATIC(TarPlugin, _tarPluginInstance);

TarPlugin::TarPlugin(QObject *parent)
    : QGCCorePlugin(parent)
    , _router(new TarRouter(this))
    , _network(new TarFieldNetwork(this))
    , _rosbag(new TarRosbag(_network, this))
    , _health(new TarHealth(_network, _rosbag, this))
    , _assistant(new TarAssistant(_router, this))
    , _batteryGuard(new TarBatteryGuard(this))
{
    _assistant->setRosbag(_rosbag);
    qCDebug(TarPluginLog) << this;
}

QGCCorePlugin *TarPlugin::instance()
{
    return _tarPluginInstance();
}

void TarPlugin::init()
{
    QGCCorePlugin::init();
    // Defer until the event loop runs so LinkManager has finished its own startup.
    QTimer::singleShot(0, _router, &TarRouter::init);
    // Same for the hard-coded UAV/UGV comm links: create them after the saved links are loaded.
    QTimer::singleShot(0, _network, &TarFieldNetwork::init);
    _batteryGuard->init();
}

void TarPlugin::cleanup()
{
    _health->shutdown();
    _router->shutdown();
    QGCCorePlugin::cleanup();
}

QQmlApplicationEngine *TarPlugin::createQmlApplicationEngine(QObject *parent)
{
    QQmlApplicationEngine *engine = QGCCorePlugin::createQmlApplicationEngine(parent);
    engine->rootContext()->setContextProperty(QStringLiteral("tarRouter"), _router);
    engine->rootContext()->setContextProperty(QStringLiteral("tarAssistant"), _assistant);
    engine->rootContext()->setContextProperty(QStringLiteral("tarRosbag"), _rosbag);
    engine->rootContext()->setContextProperty(QStringLiteral("tarHealth"), _health);
    engine->rootContext()->setContextProperty(QStringLiteral("tarBatteryGuard"), _batteryGuard);
    return engine;
}

void TarPlugin::createRootWindow(QQmlApplicationEngine *qmlEngine)
{
    QGCCorePlugin::createRootWindow(qmlEngine);
    _assistant->setQmlEngine(qmlEngine);

    // The chat and health sidebars are added to the main window's content item so they stay put while views and
    // toolbar indicators are recreated; their state lives in TarAssistant / TarHealth.
    QQuickWindow *window = qobject_cast<QQuickWindow *>(qmlEngine->rootObjects().value(0));
    if (!window) {
        qCWarning(TarPluginLog) << "No root window; sidebars not created";
        return;
    }
    _addPanel(qmlEngine, window, QStringLiteral("qrc:/tar/qml/AssistantPanel.qml"));
    _addPanel(qmlEngine, window, QStringLiteral("qrc:/tar/qml/HealthPanel.qml"));
    _addPanel(qmlEngine, window, QStringLiteral("qrc:/tar/qml/BatteryGuardOverlay.qml"));
}

void TarPlugin::_addPanel(QQmlApplicationEngine *engine, QQuickWindow *window, const QString &url)
{
    QQmlComponent component(engine, QUrl(url));
    QObject *object = component.beginCreate(engine->rootContext());
    QQuickItem *panel = qobject_cast<QQuickItem *>(object);
    if (!panel) {
        qCWarning(TarPluginLog) << "Sidebar" << url << "failed to load:" << component.errors();
        delete object;
        return;
    }
    panel->setParentItem(window->contentItem());
    panel->setParent(window->contentItem());
    component.completeCreate();
}

const QVariantList &TarPlugin::toolBarIndicators()
{
    static const QVariantList indicators = []() {
        QVariantList list = QGCCorePlugin::instance()->QGCCorePlugin::toolBarIndicators();
        list.prepend(QVariant::fromValue(QUrl::fromUserInput(QStringLiteral("qrc:/tar/qml/RouterIndicator.qml"))));
        list.prepend(QVariant::fromValue(QUrl::fromUserInput(QStringLiteral("qrc:/tar/qml/RosbagIndicator.qml"))));
        list.prepend(QVariant::fromValue(QUrl::fromUserInput(QStringLiteral("qrc:/tar/qml/HealthIndicator.qml"))));
        list.prepend(QVariant::fromValue(QUrl::fromUserInput(QStringLiteral("qrc:/tar/qml/AssistantIndicator.qml"))));
        return list;
    }();
    return indicators;
}

bool TarPlugin::mavlinkOutgoingMessageAllowedThreadSafe(Vehicle *vehicle, const mavlink_message_t &message)
{
    return _batteryGuard->outgoingMessageAllowedThreadSafe(vehicle, message);
}

QObject *TarPlugin::batteryGuardObject() const
{
    return _batteryGuard;
}

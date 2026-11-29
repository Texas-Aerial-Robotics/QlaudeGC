#pragma once

#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QVariantList>

#include "TarHealthMonitor.h"

class TarFieldNetwork;
class TarRosbag;

/// Vehicle health for both TAR vehicles (one TarHealthMonitor each) and the health sidebar's state.
/// Exposed to QML as the `tarHealth` context property.
class TarHealth : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList monitors    READ monitorsList   CONSTANT)
    Q_PROPERTY(QObject *network         READ network        CONSTANT)
    Q_PROPERTY(int      level           READ level          NOTIFY updated)   ///< worst of the vehicles (TarHealthLogic::Level)
    Q_PROPERTY(bool     panelVisible    READ panelVisible   WRITE setPanelVisible   NOTIFY panelVisibleChanged)
    Q_PROPERTY(double   panelWidth      READ panelWidth     WRITE setPanelWidth     NOTIFY panelWidthChanged)

public:
    /// The ssh key, ROS domain, setup scripts and bag folder come from rosbag's recorder for the same vehicle.
    TarHealth(TarFieldNetwork *network, TarRosbag *rosbag, QObject *parent = nullptr);

    void shutdown();

    QVariantList monitorsList() const;
    const QList<TarHealthMonitor *> &monitors() const { return _monitors; }
    QObject *network() const;
    int level() const;

    bool panelVisible() const { return _panelVisible; }
    void setPanelVisible(bool visible);
    double panelWidth() const { return _panelWidth; }
    void setPanelWidth(double width);

    /// One line per vehicle.
    QString statusText() const;

signals:
    void updated();
    void panelVisibleChanged();
    void panelWidthChanged();

private:
    TarFieldNetwork *_network = nullptr;
    QList<TarHealthMonitor *> _monitors;
    bool _panelVisible = false;
    double _panelWidth = 400;
};

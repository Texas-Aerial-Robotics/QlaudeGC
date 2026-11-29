#include "TarHealth.h"

#include <QtCore/QSettings>

#include "TarFieldNetwork.h"
#include "TarRosbag.h"

namespace {

constexpr const char *kPanelVisibleKey = "TarHealth/panelVisible";
constexpr const char *kPanelWidthKey = "TarHealth/panelWidth";

} // namespace

TarHealth::TarHealth(TarFieldNetwork *network, TarRosbag *rosbag, QObject *parent)
    : QObject(parent)
    , _network(network)
{
    QSettings settings;
    _panelVisible = settings.value(QLatin1String(kPanelVisibleKey), false).toBool();
    _panelWidth = settings.value(QLatin1String(kPanelWidthKey), 400).toDouble();
    for (const TarFieldVehicle &vehicle : TarFieldNetwork::vehicles()) {
        auto *m = new TarHealthMonitor(vehicle, network, rosbag ? rosbag->recorder(vehicle.id) : nullptr, this);
        (void) connect(m, &TarHealthMonitor::updated, this, &TarHealth::updated);
        _monitors << m;
    }
}

void TarHealth::shutdown()
{
    for (TarHealthMonitor *m : _monitors) {
        m->shutdown();
    }
}

QVariantList TarHealth::monitorsList() const
{
    QVariantList list;
    for (TarHealthMonitor *m : _monitors) {
        list << QVariant::fromValue(static_cast<QObject *>(m));
    }
    return list;
}

QObject *TarHealth::network() const
{
    return _network;
}

int TarHealth::level() const
{
    TarHealthLogic::Level level = TarHealthLogic::Unknown;
    for (const TarHealthMonitor *m : _monitors) {
        level = TarHealthLogic::worst(level, static_cast<TarHealthLogic::Level>(m->level()));
    }
    return level;
}

void TarHealth::setPanelVisible(bool visible)
{
    if (visible == _panelVisible) {
        return;
    }
    _panelVisible = visible;
    QSettings().setValue(QLatin1String(kPanelVisibleKey), visible);
    emit panelVisibleChanged();
}

void TarHealth::setPanelWidth(double width)
{
    if (qFuzzyCompare(width, _panelWidth)) {
        return;
    }
    _panelWidth = width;
    QSettings().setValue(QLatin1String(kPanelWidthKey), width);
    emit panelWidthChanged();
}

QString TarHealth::statusText() const
{
    QStringList lines;
    for (const TarHealthMonitor *m : _monitors) {
        lines << m->statusText();
    }
    return lines.join(QLatin1Char('\n'));
}

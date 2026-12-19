#pragma once

#include <QMap>
#include <QSet>

class QWidget;
class MeshModuleControllerService;
class VisualWidgetService;

namespace CaveBoltRepair
{
struct Report
{
    QMap<int, int> byStage;
    bool complete = false;
};

Report review(QWidget* parent, MeshModuleControllerService* service, VisualWidgetService* visual,
              const QMap<int, int>& removalBySource, const QSet<int>& inactiveMaterials, int lastStage);
}

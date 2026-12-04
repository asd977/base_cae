#pragma once

#include "core_global.h"

#include <QHash>
#include <QSet>
#include <QString>
#include <QVector>

#include <vtkSmartPointer.h>

class vtkActor;
class vtkPolyData;
class vtkPolyDataMapper;
class vtkUnstructuredGrid;

struct CORE_EXPORT HighlightStyle
{
    double r = 1.0;
    double g = 0.58;
    double b = 0.12;
    double opacity = 0.65;
    bool lighting = false;
    bool edgeVisible = true;
    double edgeR = 0.12;
    double edgeG = 0.12;
    double edgeB = 0.12;
    double lineWidth = 2.0;
    double pointSize = 6.0;
    double polygonOffsetFactor = -2.0;
    double polygonOffsetUnits = -4.0;

    static HighlightStyle draftCutPlane()
    {
        HighlightStyle s;
        s.r = 0.14; s.g = 0.68; s.b = 1.0;
        s.opacity = 0.36;
        s.edgeVisible = false;
        s.polygonOffsetFactor = -3.0;
        s.polygonOffsetUnits = -6.0;
        return s;
    }

    static HighlightStyle savedCutPlane()
    {
        HighlightStyle s;
        s.r = 1.0; s.g = 0.82; s.b = 0.10;
        s.opacity = 0.28;
        s.edgeVisible = false;
        s.polygonOffsetFactor = -3.0;
        s.polygonOffsetUnits = -6.0;
        return s;
    }

    static HighlightStyle selectedPartitionRegion()
    {
        HighlightStyle s;
        s.r = 1.0; s.g = 0.58; s.b = 0.12;
        s.opacity = 0.52;
        s.lighting = true;
        s.edgeVisible = false;
        s.polygonOffsetFactor = -2.0;
        s.polygonOffsetUnits = -4.0;
        return s;
    }

    static HighlightStyle unselectedPartitionRegion()
    {
        HighlightStyle s;
        s.r = 0.26; s.g = 0.74; s.b = 0.82;
        s.opacity = 0.16;
        s.lighting = true;
        s.edgeVisible = false;
        s.polygonOffsetFactor = -1.0;
        s.polygonOffsetUnits = -2.0;
        return s;
    }

    static HighlightStyle meshSelection()
    {
        HighlightStyle s;
        s.r = 1.0; s.g = 0.52; s.b = 0.08;
        s.opacity = 0.72;
        s.edgeVisible = true;
        s.edgeR = 0.78; s.edgeG = 0.24; s.edgeB = 0.02;
        s.lineWidth = 1.8;
        s.polygonOffsetFactor = -2.0;
        s.polygonOffsetUnits = -4.0;
        return s;
    }

    static HighlightStyle meshHover()
    {
        HighlightStyle s;
        s.r = 0.18; s.g = 0.75; s.b = 1.0;
        s.opacity = 0.45;
        s.edgeVisible = true;
        s.edgeR = 0.05; s.edgeG = 0.42; s.edgeB = 0.85;
        s.lineWidth = 2.2;
        s.polygonOffsetFactor = -2.5;
        s.polygonOffsetUnits = -5.0;
        return s;
    }
};

// Unified, actor-reusing VTK highlight overlay shared across all CAE plugins.
// Channels isolate independent features (e.g. "partition.cutter", "partition.region",
// "mesh.group.preview", "selection.hover") while reusing vtkActor/vtkPolyDataMapper
// in place to avoid VTK pipeline churn and UI lag.
class CORE_EXPORT HighlightOverlay
{
  public:
    static HighlightOverlay& instance();

    // Update or create a highlight slot with PolyData (reuses existing Actor/Mapper in place).
    bool setPolyData(const QString& channel,
                     const QString& key,
                     const QString& group,
                     const QString& displayName,
                     vtkPolyData* poly,
                     const HighlightStyle& style,
                     bool renderNow = false);

    // O(1) style/visibility update on an existing slot without touching geometry or recreating actors.
    bool setStyle(const QString& channel,
                  const QString& key,
                  const HighlightStyle& style,
                  bool visible = true,
                  bool renderNow = false);

    // Highlight a subset of 3D/2D cells from a vtkUnstructuredGrid (extracts outer surface for fast rendering).
    bool setMeshCells(const QString& channel,
                      const QString& key,
                      const QString& group,
                      const QString& displayName,
                      vtkUnstructuredGrid* grid,
                      const QVector<qint64>& cellIds,
                      const HighlightStyle& style,
                      bool renderNow = false,
                      int maxCells = 100000);

    bool hasSlot(const QString& channel, const QString& key) const;

    // Hide pooled slots in a channel that are not in activeKeys (avoids actor churn during drags).
    void hideUnusedKeys(const QString& channel,
                        const QSet<QString>& activeKeys,
                        bool renderNow = false);

    // Remove all actors belonging to a channel from VisualWidgetService.
    void clearChannel(const QString& channel, bool renderNow = false);

    // Remove all highlight channels.
    void clearAll(bool renderNow = false);

    // Trigger a single batched render on VisualWidgetService.
    void render();

  private:
    struct Slot
    {
        QString propId;
        QString group;
        vtkSmartPointer<vtkPolyData> polyData;
        vtkSmartPointer<vtkPolyDataMapper> mapper;
        vtkSmartPointer<vtkActor> actor;
    };

    HighlightOverlay() = default;
    ~HighlightOverlay() = default;
    HighlightOverlay(const HighlightOverlay&) = delete;
    HighlightOverlay& operator=(const HighlightOverlay&) = delete;

    static QString makePropId(const QString& channel, const QString& key);
    static void applyStyle(vtkActor* actor, vtkPolyDataMapper* mapper, const HighlightStyle& style);
    Slot* ensureSlot(const QString& channel,
                     const QString& key,
                     const QString& group,
                     const QString& displayName);

    QHash<QString, QHash<QString, Slot>> m_channels;
};

#pragma once

#include <BasePage.h>

#include "PostDeformationProfile.h"

#include <QColor>
#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QVector>

#include <vtkSmartPointer.h>

class VisualWidgetService;
class vtkActor;
class vtkActor2D;
class vtkPolyData;
class vtkPolyDataMapper;
class vtkUnstructuredGrid;

namespace Ui
{
class PostContourReaderWidget;
}

class PostContourReaderWidget : public BasePage
{
    Q_OBJECT
  public:
    explicit PostContourReaderWidget(QWidget* parent = nullptr);
    ~PostContourReaderWidget() override;

    void beforeLoad() override;
    void beforeUnload() override;

    QJsonObject saveJson() override;
    void loadJson(const QJsonObject& obj) override;

  private slots:
    void onSourceModeChanged(int index);
    void onAnalysisChanged(int index);
    void onResultDirChanged(int index);
    void onResultTimeChanged(int index);
    void onStepChanged(int index);
    void onPlaneChanged(int index);
    void onPositionSliderChanged(int value);
    void onPositionSpinChanged(double value);
    void onScaleFactorChanged(double value);
    void onAutoScaleToggled(bool checked);
    void onAlignViewClicked();
    void onRefreshClicked();
    void onBrowseClicked();
    void onLoadClicked();
    void onClearClicked();
    void onTextVisibleChanged(bool checked);

  private:
    enum SourceMode
    {
        ModeProjectResult = 0,
        ModeExternalScr = 1
    };

    struct ScrPoint
    {
        double x = 0.0;
        double y = 0.0;
        double z = 0.0;
    };

    struct ScrLine
    {
        ScrPoint p1;
        ScrPoint p2;
        QString layer;
        int colorIndex = 7;
        int sourceLine = 0;
    };

    struct ScrText
    {
        ScrPoint p;
        QString text;
        QString layer;
        int colorIndex = 7;
        double height = 0.0;
        double angle = 0.0;
        int sourceLine = 0;
    };

    struct ScrModel
    {
        QString filePath;
        int totalLines = 0;
        int pointDefinitionCount = 0;
        int skippedLineCount = 0;
        QVector<ScrLine> lines;
        QVector<ScrText> texts;
        QMap<QString, int> layerLineCounts;
        QMap<QString, int> layerTextCounts;
        bool hasBounds = false;
        double minX = 0.0;
        double maxX = 0.0;
        double minY = 0.0;
        double maxY = 0.0;
        double minZ = 0.0;
        double maxZ = 0.0;
    };

    Ui::PostContourReaderWidget* ui = nullptr;
    VisualWidgetService* m_visualService = nullptr;

    // Project-result deformation profile state
    QString m_selectedAnalysisKey;
    QString m_selectedResultDir;
    QString m_selectedTimeKey;
    QString m_selectedFilePath;
    QString m_loadedFilePath;
    qint64 m_loadedFileSize = -1;
    qint64 m_loadedFileModified = -1;
    vtkSmartPointer<vtkUnstructuredGrid> m_grid;
    PostDeformationProfile::BoundaryCache m_boundaryCache;
    PostDeformationProfile::ProfileResult m_lastProfile;
    bool m_useAutoScale = true;
    bool m_hasRestoredSectionCoord = false;
    double m_restoredSectionCoord = 0.0;
    bool m_resultCleared = false;

    vtkSmartPointer<vtkActor> m_origLineActor;
    vtkSmartPointer<vtkActor> m_deformedLineActor;
    vtkSmartPointer<vtkActor> m_linkLineActor;
    vtkSmartPointer<vtkActor> m_contextOutlineActor;
    QString m_contextOutlineKey;
    vtkSmartPointer<vtkActor2D> m_profileLabelActor;

    // Legacy external SCR state
    vtkSmartPointer<vtkPolyData> m_linePolyData;
    vtkSmartPointer<vtkPolyDataMapper> m_lineMapper;
    vtkSmartPointer<vtkActor> m_lineActor;
    QVector<vtkSmartPointer<vtkActor2D>> m_textActors;
    ScrModel m_model;
    bool m_lineActorAttached = false;

    bool ensureVisualService();
    SourceMode currentSourceMode() const;
    void updateModeVisibility();
    void refreshResultGroups(bool forceReloadGrid = false);
    void populateDisplacementFiles(const QString& projectDir,
                                   const QString& sourceDir,
                                   const QString& frameKey,
                                   const QString& preferredFile);
    bool loadSelectedGrid(bool resetCamera);
    void syncSectionRangeForCurrentPlane(bool preserveCoord);
    void rebuildAndDisplayProfile(bool resetCamera);
    void updateContextOutlineActor();
    void buildProfileLabelActor();
    void alignCameraToSection();

    bool parseScrFile(const QString& filePath, ScrModel& model, QString* errorMessage) const;
    void displayModel(bool resetCamera = true);
    void buildLineActor();
    void buildTextActors();
    void removeActorsFromRenderer(bool renderNow = true);
    void setStatusMessage(const QString& message);

    static QColor aciColor(int colorIndex);
    static void includePointInBounds(ScrModel& model, const ScrPoint& p);
};

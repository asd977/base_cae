#pragma once

#include <BasePage.h>
#include <QSet>
#include <QStringList>
#include <QVector>
#include <vtkSmartPointer.h>
#include <vtkType.h>

class QResizeEvent;
class vtkStaticCellLocator;
class vtkUnstructuredGrid;

namespace Ui
{
class GeoStressMeasurePointPage;
}

class GeoStressMeasurePointPage : public BasePage
{
    Q_OBJECT
  public:
    struct MeasurePoint
    {
        QString x;
        QString y;
        QString z;
        QString sgx;
        QString sgy;
        QString sgz;
        QString txy;
        QString tyz;
        QString tzx;
    };

    explicit GeoStressMeasurePointPage(QWidget* parent = nullptr);
    ~GeoStressMeasurePointPage() override;

    void beforeLoad() override;
    void beforeUnload() override;

    QJsonObject saveJson() override;
    void loadJson(const QJsonObject& obj) override;

    MeasurePoint point() const;
    QVector<MeasurePoint> points() const;

  protected:
    void resizeEvent(QResizeEvent* event) override;

  private slots:
    void onClearClicked();
    void onImportClicked();
    void onAddManualRowClicked();
    void onAppendSelectedPointsClicked();
    void onRemoveRowsClicked();
    void onTableSelectionChanged();
    void onCellChanged(int row, int col);

  private:
    enum Column
    {
        ColX = 0,
        ColY,
        ColZ,
        ColSgx,
        ColSgy,
        ColSgz,
        ColTxy,
        ColTyz,
        ColTzx,
        ColCount
    };

    int currentDimension() const;
    void applyDimensionUi();
    void configureTableAppearance();
    void fitColumnWidths();
    void refreshPointDomainStatus();
    void updateSummaryAndButtons();
    void updateViewportMarkers();
    void clearViewportMarkers();
    bool hasCoordinate(double x, double y, double z) const;
    bool appendImportedValues(const QStringList& values);
    int appendRow(const QString& x, const QString& y, const QString& z,
                  const QString& sgx, const QString& sgy, const QString& sgz,
                  const QString& txy, const QString& tyz, const QString& tzx);
    QString cellText(int row, int col) const;
    void setCellText(int row, int col, const QString& text);
    QString markerActorId() const;
    QString outsideMarkerActorId() const;

  private:
    Ui::GeoStressMeasurePointPage* ui = nullptr;
    bool m_isActive = false;
    bool m_suppressCellChanged = false;
    QSet<int> m_outsideRows;
    vtkSmartPointer<vtkStaticCellLocator> m_solidCellLocator;
    const vtkUnstructuredGrid* m_locatorGridPtr = nullptr;
    vtkMTimeType m_locatorGridMTime = 0;
};

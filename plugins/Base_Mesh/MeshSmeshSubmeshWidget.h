#pragma once
#include <BasePage.h>
#include <SmeshWorkflowData.h>
#include "core/MeshControlSelectionPresentation.h"
#include <functional>
#include <QSet>
class QListWidget;
class QLineEdit;
class QDoubleSpinBox;
class QComboBox;
class QCheckBox;
class QLabel;
class QEvent;
class QPushButton;
class QSpinBox;

// Adapted to this application's CAD service from TMSR's scoped Tet settings.
class MeshSmeshSubmeshWidget final : public BasePage {
    Q_OBJECT
public:
    explicit MeshSmeshSubmeshWidget(int dimension, QWidget* parent = nullptr);
    ~MeshSmeshSubmeshWidget() override;
    void beforeLoad() override;
    void beforeUnload() override;
    QJsonObject saveJson() override;
    void loadJson(const QJsonObject&) override;
    SmeshSubmeshSettings settings() const;
    void setDisplayName(const QString& name);
    void applyDomainPreset(const QString& displayName, const QVector<int>& entityIds,
                           double maxSize, int minMode, double minSize,
                           int fineness, int surfaceCurvature,
                           int algorithmMode = SmeshMeshOptions::Inherit,
                           int optimizeMode = -1);
    void addForceTetVolume(int volumeUiId);
    void setAvailableEntities(std::function<QStringList(int)> provider) { m_available=std::move(provider); }
    // A solid claimed by a sweep is not an ordinary volume-meshing scope.
    void setReservedVolumeIds(std::function<QSet<int>()> provider) { m_reservedVolumes=std::move(provider); }
    void refreshEntities();
signals:
    void configurationChanged();
    void computeRequested(const QString& uuid);
    void computeSingleDomainRequested(const QString& uuid);
protected:
    bool event(QEvent* event) override;
private:
    void stopGeometryPick();
    void updateSelection();
    void updateSizeRecommendationControls();
    void recommendSize();
    int m_dimension;
    QVector<int> m_selected;
    std::function<QStringList(int)> m_available;
    std::function<QSet<int>()> m_reservedVolumes;
    QListWidget* m_entities;
    QPushButton* m_pick = nullptr;
    QLabel* m_selectionCount = nullptr;
    bool m_picking = false;
    MeshControlSelectionPresentation m_selectionPresentation;
    QLineEdit* m_name;
    QDoubleSpinBox* m_max;
    QPushButton* m_recommendSize;
    QDoubleSpinBox* m_min;
    QComboBox* m_minMode;
    QComboBox* m_fineness = nullptr;
    QComboBox* m_optimize = nullptr;
    QComboBox* m_curvature = nullptr;
    QComboBox* m_scope = nullptr;
    QComboBox* m_algorithmMode = nullptr;
    QSpinBox* m_segments = nullptr;
    QDoubleSpinBox* m_bias = nullptr;
    QSpinBox* m_faceCurvature = nullptr;
};

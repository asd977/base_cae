#pragma once
#ifndef EARTHROCKFILLDAMDIALOG_H
#define EARTHROCKFILLDAMDIALOG_H

#include "BasePage.h"
#include "../builders/TemplateGeometryBuilder.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPixmap>

class QResizeEvent;
class QShowEvent;

class EarthRockfillDamDialog : public BasePage
{
    Q_OBJECT
  public:
    explicit EarthRockfillDamDialog(QWidget* parent = nullptr);
    QJsonObject saveJson() override;
    void loadJson(const QJsonObject& obj) override;
    void beforeLoad() override {}
    void beforeUnload() override {}
    void applyPreset(int presetIndex);

  protected:
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;

  private slots:
    void onPreviewClicked();
    void onGenerateClicked();
    void onLinkGeologyToggled(bool checked);
    void updateConditionalFields();

  private:
    void initUi();
    EarthRockfillDamParams collectParams() const;
    void syncAutoDerivedFields();
    void updateDiagram();
    void refreshGeologyCombo();
    void applyTargetGeologyDefaults();

    QComboBox* m_damTypeCombo = nullptr;
    QFormLayout* m_mainForm = nullptr;
    QLineEdit* hEdit = nullptr;
    QLineEdit* crestEdit = nullptr;
    QLineEdit* upRatioEdit = nullptr;
    QLineEdit* downRatioEdit = nullptr;
    QLineEdit* lenEdit = nullptr;
    QLineEdit* layerEdit = nullptr;
    QCheckBox* m_enableFoundation = nullptr;
    QCheckBox* m_enableCutoffWall = nullptr;

    QGroupBox* m_advancedGroup = nullptr;
    QFormLayout* m_advancedForm = nullptr;
    QCheckBox* m_autoFitCheck = nullptr;
    QLineEdit* coreWidthEdit = nullptr;
    QLineEdit* coreBottomEdit = nullptr;
    QLineEdit* filterWidthEdit = nullptr;
    QLineEdit* coreOffsetEdit = nullptr;
    QLineEdit* faceSlabThickEdit = nullptr;
    QLineEdit* cushionWidthEdit = nullptr;
    QLineEdit* drainHeightRatioEdit = nullptr;
    QLineEdit* m_foundDepthEdit = nullptr;
    QLineEdit* m_foundExtendEdit = nullptr;
    QLineEdit* m_cutoffThickEdit = nullptr;
    QLineEdit* m_cutoffDepthEdit = nullptr;

    QGroupBox* m_geoGroup = nullptr;
    QFormLayout* m_geoForm = nullptr;
    QComboBox* m_geologyCombo = nullptr;
    QLineEdit* m_posXEdit = nullptr;
    QLineEdit* m_posYEdit = nullptr;
    QLineEdit* m_posZEdit = nullptr;

    QLabel* diagramLabel = nullptr;
    QPixmap diagramPixmap;
};

#endif

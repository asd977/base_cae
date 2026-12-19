#pragma once
#ifndef GRAVITYDAMDIALOG_H
#define GRAVITYDAMDIALOG_H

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

class GravityDamDialog : public BasePage
{
    Q_OBJECT
  public:
    explicit GravityDamDialog(QWidget* parent = nullptr);
    ~GravityDamDialog() override;

    void beforeLoad() override {}
    void beforeUnload() override {}
    QJsonObject saveJson() override;
    void loadJson(const QJsonObject& obj) override;
    void applyPreset(int presetIndex);

  protected:
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

  private slots:
    void onPreview2DClicked();
    void onGenerate3DClicked();
    void onLinkGeologyToggled(bool checked);
    void updateConditionalFields();

  private:
    void initUI();
    GravityDamParams collectParams() const;
    void syncAutoDerivedFields();
    void updateDiagram();
    void refreshGeologyCombo();
    void applyTargetGeologyDefaults();

    QFormLayout* m_mainForm = nullptr;
    QLineEdit* heightEdit = nullptr;
    QLineEdit* crestWidthEdit = nullptr;
    QLineEdit* upstreamSlopeEdit = nullptr;
    QLineEdit* downstreamSlopeEdit = nullptr;
    QLineEdit* lengthEdit = nullptr;
    QLineEdit* layerCountEdit = nullptr;
    QCheckBox* m_enableUpstreamBreak = nullptr;
    QCheckBox* m_enableGallery = nullptr;
    QCheckBox* m_enableFoundation = nullptr;

    QGroupBox* m_advancedGroup = nullptr;
    QFormLayout* m_advancedForm = nullptr;
    QCheckBox* m_autoFitCheck = nullptr;
    QLineEdit* m_upstreamBreakRatioEdit = nullptr;
    QLineEdit* m_galleryWidthEdit = nullptr;
    QLineEdit* m_galleryHeightEdit = nullptr;
    QLineEdit* m_foundDepthEdit = nullptr;
    QLineEdit* m_foundUpExtEdit = nullptr;
    QLineEdit* m_foundDownExtEdit = nullptr;
    QLineEdit* xEdit = nullptr;
    QLineEdit* yEdit = nullptr;
    QLineEdit* zEdit = nullptr;

    QGroupBox* m_geoGroup = nullptr;
    QFormLayout* m_geoForm = nullptr;
    QComboBox* m_geologyCombo = nullptr;

    QLabel* diagramLabel = nullptr;
    QPixmap diagramPixmap;
};

#endif // GRAVITYDAMDIALOG_H

#pragma once

#include <BasePage.h>

#include <QJsonObject>
#include <QString>
#include <QStringList>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

class GeneralStaticWidget : public BasePage
{
    Q_OBJECT

  public:
    explicit GeneralStaticWidget(QWidget* parent = nullptr);
    ~GeneralStaticWidget() override = default;

    void beforeLoad() override;
    void beforeUnload() override;
    QJsonObject saveJson() override;
    void loadJson(const QJsonObject& obj) override;

    bool validateInputs(QString* errorMessage = nullptr) const;
    bool exportIslopDatFile() const;
    void setLoadSummary(const QStringList& loadTitles);
    Q_INVOKABLE void setComputing(bool computing);

  signals:
    void computeRequested();
    void stopRequested();
    void addLoadRequested(const QString& kind);

  private slots:
    void onComputeClicked();

  private:
    void updateMethodUi();
    bool exportMaterialMappingsFile() const;
    bool exportTdtraceDatFile() const;

  private:
    QComboBox* m_methodCombo = nullptr;
    QSpinBox* m_loadStepsSpin = nullptr;
    QLabel* m_maxIterLabel = nullptr;
    QSpinBox* m_maxIterSpin = nullptr;
    QLabel* m_toleranceLabel = nullptr;
    QLineEdit* m_toleranceEdit = nullptr;
    QLabel* m_loadSummaryLabel = nullptr;
    QPushButton* m_computeBtn = nullptr;
};

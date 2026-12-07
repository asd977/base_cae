#pragma once

#include <QGroupBox>
#include <QJsonArray>

class QCheckBox;
class QLabel;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QTableWidget;

// An inline result within the originating settings page, never a window.
class MeshAutomaticPlanWidget : public QGroupBox
{
    Q_OBJECT
public:
    explicit MeshAutomaticPlanWidget(QWidget* parent = nullptr);
    void setBusy(bool planning);
    void setPlan(const QString& summary, const QJsonArray& rows, bool executable,
                 bool hasEdges, bool hasFaces, bool showEdges = true, bool showFaces = true,
                 bool simplifiedTopologyPreview = false);
    void setMessage(const QString& message, bool error = false);
    bool hasPlan() const { return m_hasPlan; }

signals:
    void regionSelected(int volumeId);
    void assignRequested(int volumeId);
    void partitionRequested(int volumeId);
    void forceTetRequested(int volumeId);
    void generateRequested();
    void cancelRequested();
    void edgesVisibilityChanged(bool visible);
    void facesVisibilityChanged(bool visible);

private:
    int selectedVolume() const;
    void updateSelection();
    void applyFilter();
    void updateActions();

    QLabel* m_status = nullptr;
    QLabel* m_simplifiedNotice = nullptr;
    QLabel* m_summary = nullptr;
    QLabel* m_empty = nullptr;
    QWidget* m_filters = nullptr;
    QWidget* m_regionActions = nullptr;
    QCheckBox* m_onlyBlocked = nullptr;
    QCheckBox* m_showEdges = nullptr;
    QCheckBox* m_showFaces = nullptr;
    QTableWidget* m_table = nullptr;
    QPlainTextEdit* m_details = nullptr;
    QProgressBar* m_progress = nullptr;
    QPushButton* m_adjust = nullptr;
    QPushButton* m_generate = nullptr;
    QPushButton* m_cancel = nullptr;
    QPushButton* m_copy = nullptr;
    QString m_report;
    bool m_hasPlan = false;
    bool m_executable = false;
    bool m_busy = false;
};

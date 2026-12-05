#ifndef OUTPUTWIDGET_H
#define OUTPUTWIDGET_H

#include <QVector>
#include <QWidget>

class QComboBox;
class QLineEdit;
class QShowEvent;

namespace Ui
{
class OutputWidget;
}

class OutputWidget : public QWidget
{
    Q_OBJECT

  public:
    explicit OutputWidget(QWidget* parent = nullptr);
    ~OutputWidget();

    void outputMessage(const QString& str);
    void showEvent(QShowEvent* event) override;

  private slots:
    void onClearClicked();
    void rebuildFilteredView();

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    enum class LogLevel
    {
        Info = 0,
        Warning = 1,
        Error = 2
    };

    struct LogEntry
    {
        QString text;
        LogLevel level = LogLevel::Info;
    };

    static LogLevel classifyLevel(const QString& str);
    bool matchesFilter(const LogEntry& entry) const;
    void appendFormattedLine(const LogEntry& entry);

    Ui::OutputWidget* ui;
    QComboBox* m_levelFilter = nullptr;
    QLineEdit* m_searchEdit = nullptr;
    QVector<LogEntry> m_entries;
    static constexpr int kMaxStoredEntries = 5000;
};

#endif // OUTPUTWIDGET_H

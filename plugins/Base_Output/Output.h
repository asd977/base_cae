#ifndef OUTPUT_H
#define OUTPUT_H

#include <services/OutputService.h>
#include <services/UiFrameService.h>

#include <QFile>
#include <QObject>
#include <QStringList>

#include "OutputWidget.h"

class QTimer;

class Output : public QObject, public OutputService
{
    Q_OBJECT
  public:
    Output();
    ~Output() override;
    // 输出日志
    void outputLog(QString str);
    static void installQtLogBridge();

  private:
    void enqueueDiskLog(const QString& projectDir, const QString& line);
    void flushDiskLog();
    static void qtMessageHandler(QtMsgType type, const QMessageLogContext& context,
                                 const QString& msg);
    UiFrameService* m_uiFrameService = nullptr;
    // 输出日志的窗口
    OutputWidget* m_logOutputWidget = nullptr;
    QTimer* m_flushTimer = nullptr;
    QFile m_logFile;
    QString m_activeLogPath;
    QStringList m_pendingDiskLines;
};

#endif // OUTPUT_H

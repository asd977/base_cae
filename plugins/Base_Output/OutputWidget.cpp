#include "OutputWidget.h"

#include <EventManager.h>
#include <PublicConstants.h>
#include <StyleManager.h>
#include <ThemedIcon.h>
#include <QAction>
#include <QColor>
#include <QComboBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QMenu>
#include <QPushButton>
#include <QScrollBar>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTime>

#include "ui_OutputWidget.h"

OutputWidget::OutputWidget(QWidget* parent) : QWidget(parent), ui(new Ui::OutputWidget)
{
    ui->setupUi(this);
    ui->textEdit->setReadOnly(true);
    ui->textEdit->setUndoRedoEnabled(false);
    ui->textEdit->setFont(StyleManager::monospaceFont());
    ui->textEdit->document()->setMaximumBlockCount(kMaxStoredEntries);

    // Compact filter toolbar at the top of the log panel
    auto* bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("outputFilterBar"));
    bar->setAttribute(Qt::WA_StyledBackground, true);
    auto* barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(8, 5, 8, 5);
    barLayout->setSpacing(8);

    m_levelFilter = new QComboBox(bar);
    m_levelFilter->addItem(QStringLiteral("全部日志"), 0);
    m_levelFilter->addItem(QStringLiteral("警告与错误"), 1);
    m_levelFilter->addItem(QStringLiteral("仅错误"), 2);
    m_levelFilter->setMinimumWidth(116);

    auto* clearBtn = new QPushButton(QStringLiteral("清空"), bar);
    clearBtn->setObjectName(QStringLiteral("floatingClearBtn"));
    clearBtn->setIcon(ThemedIcon::icon(QStringLiteral(":/resources/actions/act-clear.svg")));
    clearBtn->setIconSize(QSize(15, 15));
    clearBtn->setCursor(Qt::PointingHandCursor);
    clearBtn->setToolTip(QStringLiteral("清空日志"));
    clearBtn->setMinimumSize(70, 26);

    barLayout->addWidget(m_levelFilter, 0);
    barLayout->addStretch(1);
    barLayout->addWidget(clearBtn, 0);
    ui->verticalLayout->insertWidget(0, bar);

    connect(clearBtn, &QPushButton::clicked, this, &OutputWidget::onClearClicked);
    connect(m_levelFilter, qOverload<int>(&QComboBox::currentIndexChanged), this,
            &OutputWidget::rebuildFilteredView);
    EventManager::instance().registerHandler(
        PublicConstants::kEventUiThemeChanged, this,
        [this](const QVariantMap&) {
            if (!m_entries.isEmpty())
                rebuildFilteredView();
        });

    // Add right-click context menu to clear log
    ui->textEdit->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(ui->textEdit, &QWidget::customContextMenuRequested, this,
            [this](const QPoint& pos)
            {
                QMenu* menu = ui->textEdit->createStandardContextMenu();
                menu->addSeparator();
                QAction* clearAct = menu->addAction(
                    ThemedIcon::icon(QStringLiteral(":/resources/actions/act-clear.svg")),
                    QStringLiteral("清空日志"));
                connect(clearAct, &QAction::triggered, this, &OutputWidget::onClearClicked);
                menu->exec(ui->textEdit->mapToGlobal(pos));
                delete menu;
            });
}

OutputWidget::LogLevel OutputWidget::classifyLevel(const QString& str)
{
    if (str.contains(QStringLiteral("错误")) || str.contains(QStringLiteral("失败")) ||
        str.contains(QStringLiteral("异常")) || str.contains(QStringLiteral("[ERROR]"), Qt::CaseInsensitive) ||
        str.contains(QStringLiteral("FATAL"), Qt::CaseInsensitive))
    {
        return LogLevel::Error;
    }
    if (str.contains(QStringLiteral("警告")) || str.contains(QStringLiteral("跳过")) ||
        str.contains(QStringLiteral("[WARN]"), Qt::CaseInsensitive) ||
        str.contains(QStringLiteral("WARNING"), Qt::CaseInsensitive))
    {
        return LogLevel::Warning;
    }
    return LogLevel::Info;
}

bool OutputWidget::matchesFilter(const LogEntry& entry) const
{
    const int minLevel = m_levelFilter ? m_levelFilter->currentData().toInt() : 0;
    return static_cast<int>(entry.level) >= minLevel;
}

void OutputWidget::appendFormattedLine(const LogEntry& entry)
{
    QTextCursor cursor(ui->textEdit->document());
    cursor.movePosition(QTextCursor::End);
    if (!ui->textEdit->document()->isEmpty())
        cursor.insertBlock();

    QTextCharFormat fmt;
    const bool darkTheme = StyleManager::currentThemeName() == QLatin1String("dark");
    if (entry.level == LogLevel::Error)
    {
        fmt.setForeground(darkTheme ? QColor(QStringLiteral("#f47979"))
                                    : QColor(QStringLiteral("#c62828")));
    }
    else if (entry.level == LogLevel::Warning)
    {
        fmt.setForeground(darkTheme ? QColor(QStringLiteral("#f0b356"))
                                    : QColor(QStringLiteral("#b45d06")));
    }
    cursor.setCharFormat(fmt);
    cursor.insertText(entry.text);
}

void OutputWidget::outputMessage(const QString& str)
{
    auto hasTimestampPrefix = [](const QString& s) {
        if (s.size() >= 10 && s[0] == QLatin1Char('[') && s[3] == QLatin1Char(':') &&
            s[6] == QLatin1Char(':') && s[9] == QLatin1Char(']'))
            return true;
        if (s.size() >= 21 && s[0] == QLatin1Char('[') && s[5] == QLatin1Char('-') &&
            s[8] == QLatin1Char('-') && s[11] == QLatin1Char(' '))
            return true;
        return false;
    };
    const QString stamped = hasTimestampPrefix(str)
        ? str
        : (QTime::currentTime().toString(QStringLiteral("[HH:mm:ss] ")) + str);
    LogEntry entry{stamped, classifyLevel(str)};
    if (m_entries.size() >= kMaxStoredEntries)
        m_entries.remove(0, m_entries.size() - kMaxStoredEntries + 1);
    m_entries.push_back(entry);

    if (!matchesFilter(entry))
        return;

    auto* sb = ui->textEdit->verticalScrollBar();
    const bool stickToBottom = !sb || (sb->value() >= sb->maximum() - 4);
    appendFormattedLine(entry);
    if (stickToBottom && sb)
        sb->setValue(sb->maximum());
}

void OutputWidget::rebuildFilteredView()
{
    ui->textEdit->setUpdatesEnabled(false);
    ui->textEdit->clear();
    for (const LogEntry& entry : std::as_const(m_entries))
    {
        if (matchesFilter(entry))
            appendFormattedLine(entry);
    }
    ui->textEdit->setUpdatesEnabled(true);
    if (auto* sb = ui->textEdit->verticalScrollBar())
        sb->setValue(sb->maximum());
}

void OutputWidget::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    if (auto* sb = ui->textEdit->verticalScrollBar())
        sb->setValue(sb->maximum());
}

void OutputWidget::onClearClicked()
{
    m_entries.clear();
    ui->textEdit->clear();
}

bool OutputWidget::eventFilter(QObject* watched, QEvent* event)
{
    return QWidget::eventFilter(watched, event);
}

OutputWidget::~OutputWidget()
{
    delete ui;
}

#pragma once

#include <core_global.h>

#include <QApplication>
#include <QFont>
#include <QIcon>
#include <QString>

class QWidget;

class CORE_EXPORT StyleManager
{
  public:
    static bool applyStyleSheet(QApplication& app, const QString& resourcePath);

    // Supported theme ids: light / blue / dark.
    static bool applyTheme(QApplication& app, const QString& themeName);
    static QString normalizeThemeName(const QString& themeName);
    static QString currentThemeName();
    static QString themeDisplayName(const QString& themeName);
    static QFont defaultUiFont();
    static QFont monospaceFont();
    static QIcon appIcon();
    static void applyNativeWindowIcon(QWidget* window);
    static void ensureCheckStyle(QApplication& app);
    static void setStatusTone(QWidget* widget, const QString& tone);

  private:
    static QString themeResourcePath(const QString& themeName);
};

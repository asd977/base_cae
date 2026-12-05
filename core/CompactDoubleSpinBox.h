#pragma once

#include <QDoubleSpinBox>
#include <QRegularExpression>
#include <cmath>
#include <string>
#include "NumericText.h"

// Supports scientific notation (e.g. 1.5e-7, 2.5E10) and simple arithmetic
// expressions (e.g. 2850 - 45.5, 12.6 / 2, (10 + 5) * 2) while preserving
// Qt range/stepping and compact display without trailing zeros.
class CompactDoubleSpinBox : public QDoubleSpinBox
{
public:
    explicit CompactDoubleSpinBox(QWidget* parent = nullptr) : QDoubleSpinBox(parent)
    {
        setValue(value());
    }

    static bool evaluateExpression(const QString& raw, double& outValue)
    {
        const std::string s = raw.trimmed().toStdString();
        if (s.empty())
            return false;

        struct Parser
        {
            const std::string& src;
            std::size_t pos = 0;

            void skipWs()
            {
                while (pos < src.size() && (src[pos] == ' ' || src[pos] == '\t'))
                    ++pos;
            }

            bool parseExpr(double& v)
            {
                if (!parseTerm(v))
                    return false;
                while (true)
                {
                    skipWs();
                    if (pos < src.size() && (src[pos] == '+' || src[pos] == '-'))
                    {
                        const char op = src[pos++];
                        double rhs = 0.0;
                        if (!parseTerm(rhs))
                            return false;
                        v = (op == '+') ? (v + rhs) : (v - rhs);
                    }
                    else
                    {
                        break;
                    }
                }
                return std::isfinite(v);
            }

            bool parseTerm(double& v)
            {
                if (!parseFactor(v))
                    return false;
                while (true)
                {
                    skipWs();
                    if (pos < src.size() && (src[pos] == '*' || src[pos] == '/'))
                    {
                        const char op = src[pos++];
                        double rhs = 0.0;
                        if (!parseFactor(rhs))
                            return false;
                        if (op == '/')
                        {
                            if (std::abs(rhs) <= 1.0e-300)
                                return false;
                            v /= rhs;
                        }
                        else
                        {
                            v *= rhs;
                        }
                    }
                    else
                    {
                        break;
                    }
                }
                return std::isfinite(v);
            }

            bool parseFactor(double& v)
            {
                skipWs();
                if (pos >= src.size())
                    return false;
                if (src[pos] == '+')
                {
                    ++pos;
                    return parseFactor(v);
                }
                if (src[pos] == '-')
                {
                    ++pos;
                    if (!parseFactor(v))
                        return false;
                    v = -v;
                    return true;
                }
                if (src[pos] == '(')
                {
                    ++pos;
                    if (!parseExpr(v))
                        return false;
                    skipWs();
                    if (pos >= src.size() || src[pos] != ')')
                        return false;
                    ++pos;
                    return true;
                }
                return parseNumber(v);
            }

            bool parseNumber(double& v)
            {
                skipWs();
                const std::size_t start = pos;
                bool hasDigit = false;
                while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9')
                {
                    hasDigit = true;
                    ++pos;
                }
                if (pos < src.size() && src[pos] == '.')
                {
                    ++pos;
                    while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9')
                    {
                        hasDigit = true;
                        ++pos;
                    }
                }
                if (!hasDigit)
                    return false;
                if (pos < src.size() && (src[pos] == 'e' || src[pos] == 'E'))
                {
                    ++pos;
                    if (pos < src.size() && (src[pos] == '+' || src[pos] == '-'))
                        ++pos;
                    bool expDigit = false;
                    while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9')
                    {
                        expDigit = true;
                        ++pos;
                    }
                    if (!expDigit)
                        return false;
                }
                try
                {
                    v = std::stod(src.substr(start, pos - start));
                    return std::isfinite(v);
                }
                catch (...)
                {
                    return false;
                }
            }
        };

        Parser p{s, 0};
        double val = 0.0;
        if (!p.parseExpr(val))
            return false;
        p.skipWs();
        if (p.pos != s.size() || !std::isfinite(val))
            return false;
        outValue = val;
        return true;
    }

protected:
    QString stripAffixes(const QString& input) const
    {
        QString s = input.trimmed();
        const QString pre = prefix();
        if (!pre.isEmpty() && s.startsWith(pre))
            s = s.mid(pre.size()).trimmed();
        const QString suf = suffix();
        if (!suf.isEmpty() && s.endsWith(suf))
            s.chop(suf.size());
        return s.trimmed();
    }

    QValidator::State validate(QString& text, int& pos) const override
    {
        const QString core = stripAffixes(text);
        if (core.isEmpty())
            return QValidator::Intermediate;

        static const QRegularExpression allowedChars(QStringLiteral("^[0-9eE.+\\-*/()\\s]+$"));
        if (!allowedChars.match(core).hasMatch())
            return QValidator::Invalid;

        double v = 0.0;
        if (evaluateExpression(core, v))
        {
            if (v >= minimum() && v <= maximum())
                return QValidator::Acceptable;
            return QValidator::Intermediate;
        }
        Q_UNUSED(pos);
        return QValidator::Intermediate;
    }

    double valueFromText(const QString& text) const override
    {
        double v = 0.0;
        if (evaluateExpression(stripAffixes(text), v))
            return v;
        return QDoubleSpinBox::valueFromText(text);
    }

    QString textFromValue(double value) const override
    {
        if (value != 0.0 && (std::abs(value) < 1.0e-5 || std::abs(value) >= 1.0e9))
            return QString::number(value, 'g', 6);
        return NumericText::trimFixedZeros(QDoubleSpinBox::textFromValue(value), locale());
    }
};

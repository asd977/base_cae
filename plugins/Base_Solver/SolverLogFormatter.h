#pragma once

#include <QRegularExpression>
#include <QString>

namespace SolverLogFormatter
{

enum class AnalysisMode
{
    Generic,
    GeoStress,       // IAUTO=6：地应力回归分析
    CaveExcavation,  // IAUTO=5：洞室开挖分析
    Dam,             // IAUTO=3：土石坝分析
    Seepage,         // IAUTO=4：渗流分析
    Slope,           // IAUTO=8：边坡分析
    GeneralStatic    // IAUTO=8：通用静力分析
};

inline AnalysisMode modeFromAnalysis(const QString& analysisKind, const QString& analysisType)
{
    // 先按 analysisType 判断：洞室工程下的地应力回归子节点，其顶层 kind 可能是 CaveExcavationAnalysis，
    // 但 analysisType 明确为“地应力回归分析”。
    if (analysisType.contains(QStringLiteral("地应力")) ||
        analysisKind == QStringLiteral("GeoStressRegression"))
        return AnalysisMode::GeoStress;
    if (analysisType.contains(QStringLiteral("洞室")) ||
        analysisKind == QStringLiteral("CaveExcavationAnalysis") ||
        analysisKind == QStringLiteral("CaveSupportComputation"))
        return AnalysisMode::CaveExcavation;
    if (analysisType.contains(QStringLiteral("土石坝")) ||
        analysisKind == QStringLiteral("DamAnalysis"))
        return AnalysisMode::Dam;
    if (analysisType.contains(QStringLiteral("渗流")) ||
        analysisKind == QStringLiteral("SeepageAnalysis"))
        return AnalysisMode::Seepage;
    if (analysisType.contains(QStringLiteral("通用静力")) ||
        analysisKind == QStringLiteral("GeneralStaticAnalysis"))
        return AnalysisMode::GeneralStatic;
    if (analysisType.contains(QStringLiteral("边坡")) ||
        analysisKind == QStringLiteral("SlopeStabilityAnalysis"))
        return AnalysisMode::Slope;
    return AnalysisMode::Generic;
}

inline QString formatLine(const QString& rawLine, AnalysisMode mode = AnalysisMode::Generic)
{
    QString line = rawLine;
    if (line.endsWith(QLatin1Char('\r')))
        line.chop(1);
    const QString trimmed = line.trimmed();
    if (trimmed.isEmpty())
        return QString();

    // 1) IKEY.DAT 控制参数分段提示（CAE09.f90:3978/4040/4180/4184，PART 5~9）：
    //    优先整体映射，绝不把 PART 5~9 误替换成吊车梁阶段。
    if (trimmed.contains(QStringLiteral("ICHAGE1"), Qt::CaseInsensitive) &&
        trimmed.contains(QStringLiteral("CHANGE OF ELEMENT ATTRIBUTES"), Qt::CaseInsensitive))
        return QStringLiteral("修改单元属性（ICHAGE1）");
    if (trimmed.contains(QStringLiteral("ICHAGE2"), Qt::CaseInsensitive) &&
        trimmed.contains(QStringLiteral("INITIAL STRESS MODIFICATION"), Qt::CaseInsensitive))
        return QStringLiteral("修正初始应力（ICHAGE2）");
    if (trimmed.contains(QStringLiteral("ICHAGE3"), Qt::CaseInsensitive) &&
        trimmed.contains(QStringLiteral("FEI MODIFICATION"), Qt::CaseInsensitive))
        return QStringLiteral("修正材料渗流参数（ICHAGE3）");
    if (trimmed.contains(QStringLiteral("ICHAGE4"), Qt::CaseInsensitive) &&
        trimmed.contains(QStringLiteral("ROU MODIFICATION"), Qt::CaseInsensitive))
        return QStringLiteral("修正材料密度（ICHAGE4）");
    if (trimmed.contains(QStringLiteral("ICHAGE5"), Qt::CaseInsensitive) &&
        trimmed.contains(QStringLiteral("IBUCK MODIFICATION"), Qt::CaseInsensitive))
        return QStringLiteral("修正材料本构类型（ICHAGE5）");

    // 2) 循环结束后输出追踪节点位移（CAE13.f90:697：FORMAT('ISTEP=',i3,' jd=',i6,'  UR=',...)）：
    //    Fortran 退出 DO ISTEP=1,NSTEP 后 ISTEP=NSTEP+1，不应误识别为进入下一个荷载步。
    static const QRegularExpression traceNodeDispRe(
        QStringLiteral(R"(^\s*ISTEP\s*=\s*\d+\s+jd\s*=\s*(\d+)\s+UR\s*=\s*(.+)$)"),
        QRegularExpression::CaseInsensitiveOption);
    if (const auto m = traceNodeDispRe.match(trimmed); m.hasMatch())
    {
        return QStringLiteral("追踪节点位移：节点=%1  位移(UR)=%2")
            .arg(m.captured(1), m.captured(2).trimmed());
    }

    // 3) 荷载步位移汇总表头（CAE13.f90:535/544）：按分析类型区分“本级/总荷载步数”与 ptot 语义
    if (trimmed.contains(QStringLiteral("NSTEP")) &&
        trimmed.contains(QStringLiteral("ISTEP")) &&
        trimmed.contains(QStringLiteral("MAXVAL_UR")))
    {
        const QString nstepCol =
            (mode == AnalysisMode::CaveExcavation) ? QStringLiteral("本级总荷载步数")
                                                   : QStringLiteral("总荷载步数");
        const QString srfCol =
            (mode == AnalysisMode::Slope) ? QStringLiteral("折减系数(SRF)")
                                          : QStringLiteral("SRF");
        QString ptotCol = QStringLiteral("ptot");
        if (mode == AnalysisMode::CaveExcavation)
            ptotCol = QStringLiteral("累计荷载释放比例");
        else if (mode == AnalysisMode::Dam || mode == AnalysisMode::Slope ||
                 mode == AnalysisMode::GeneralStatic)
            ptotCol = QStringLiteral("累计加载比例");

        if (trimmed.contains(QStringLiteral("UZ")))
        {
            return QStringLiteral("%1  当前荷载步  当前迭代次数  %2  %3  最大位移对应节点  UX  UY  UZ  最大位移分量绝对值")
                .arg(nstepCol, srfCol, ptotCol);
        }
        return QStringLiteral("%1  当前荷载步  当前迭代次数  %2  %3  最大位移对应节点  UX  UY  最大位移分量绝对值")
            .arg(nstepCol, srfCol, ptotCol);
    }

    // 4) 按分析类型解析阶段标题与专属标记
    if (mode == AnalysisMode::GeoStress)
    {
        // CAE13.f90:7126 / 7370：IFACE=0 为自重应力场，IFACE=1..N 为各侧立面应力场
        static const QRegularExpression geosStartRe(
            QStringLiteral(R"(^\s*-+\s*IFACE\s*=\s*(\d+)\s+NFA_GEO\s*=\s*(\d+))"),
            QRegularExpression::CaseInsensitiveOption);
        if (const auto m = geosStartRe.match(trimmed); m.hasMatch())
        {
            const int iface = m.captured(1).toInt();
            const int nfa = m.captured(2).toInt();
            if (iface == 0)
            {
                return nfa > 0
                           ? QStringLiteral("【地应力回归】开始计算自重应力场（IFACE=0，侧立面数=%1）").arg(nfa)
                           : QStringLiteral("【地应力回归】开始计算自重应力场（IFACE=0）");
            }
            return QStringLiteral("【地应力回归】开始计算侧立面 %1 应力场（IFACE=%1/%2）")
                .arg(iface)
                .arg(nfa);
        }

        static const QRegularExpression geosDoneRe(
            QStringLiteral(R"(^\s*GEOSTR\s*:\s*IFACE\s*=\s*(\d+)\s+NFA_GEO\s*=\s*(\d+))"),
            QRegularExpression::CaseInsensitiveOption);
        if (const auto m = geosDoneRe.match(trimmed); m.hasMatch())
        {
            const int iface = m.captured(1).toInt();
            const int nfa = m.captured(2).toInt();
            if (iface == 0)
                return QStringLiteral("【地应力回归】自重应力场计算完成（IFACE=0）");
            return QStringLiteral("【地应力回归】侧立面 %1 应力场计算完成（IFACE=%1/%2）")
                .arg(iface)
                .arg(nfa);
        }

        if (trimmed.contains(QStringLiteral("STRAT FOR GEO-STRESS REGRESSION"), Qt::CaseInsensitive))
            return QStringLiteral("【地应力回归】开始地应力回归与应力场组合");
        if (trimmed.contains(QStringLiteral("FORM GEOSTRESS REGRES LOAD"), Qt::CaseInsensitive))
            return QStringLiteral("【地应力回归】生成回归荷载数据");
    }
    else if (mode == AnalysisMode::CaveExcavation)
    {
        // PCCAE_CPU.F90：TASK 1~5
        static const QRegularExpression task1Re(
            QStringLiteral(R"((?<![A-Za-z0-9_])TASK\s+1(?![A-Za-z0-9_]))"),
            QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression task2Re(
            QStringLiteral(R"((?<![A-Za-z0-9_])TASK\s+2(?![A-Za-z0-9_]))"),
            QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression task3Re(
            QStringLiteral(R"((?<![A-Za-z0-9_])TASK\s+3(?![A-Za-z0-9_]))"),
            QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression task4Re(
            QStringLiteral(R"((?<![A-Za-z0-9_])TASK\s+4(?![A-Za-z0-9_]))"),
            QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression task5Re(
            QStringLiteral(R"((?<![A-Za-z0-9_])TASK\s+5(?![A-Za-z0-9_]))"),
            QRegularExpression::CaseInsensitiveOption);
        line.replace(task1Re, QStringLiteral("一次成洞（不加固）"));
        line.replace(task2Re, QStringLiteral("一次成洞加固"));
        line.replace(task3Re, QStringLiteral("逐级开挖（不加固）"));
        line.replace(task4Re, QStringLiteral("逐级开挖加固"));
        line.replace(task5Re, QStringLiteral("衬砌内力计算"));

        // 仅结合完整目录名/专有短语识别吊车梁阶段（J04PART / J04DCL），绝不全局替换裸 PART/DCL！
        static const QRegularExpression stagePartRe(
            QStringLiteral(R"((?<![A-Za-z0-9_])J(\d{2})PART(?![A-Za-z0-9_]))"),
            QRegularExpression::CaseInsensitiveOption);
        {
            QString out;
            int last = 0;
            auto it = stagePartRe.globalMatch(line);
            while (it.hasNext())
            {
                const auto m = it.next();
                out += line.mid(last, m.capturedStart() - last);
                out += QStringLiteral("第%1级开挖：吊车梁安装前部分释放").arg(m.captured(1).toInt());
                last = m.capturedEnd();
            }
            if (last > 0)
            {
                out += line.mid(last);
                line = out;
            }
        }

        static const QRegularExpression stageDclRe(
            QStringLiteral(R"((?<![A-Za-z0-9_])J(\d{2})DCL(?![A-Za-z0-9_]))"),
            QRegularExpression::CaseInsensitiveOption);
        {
            QString out;
            int last = 0;
            auto it = stageDclRe.globalMatch(line);
            while (it.hasNext())
            {
                const auto m = it.next();
                out += line.mid(last, m.capturedStart() - last);
                out += QStringLiteral("第%1级开挖：吊车梁安装及自重计算").arg(m.captured(1).toInt());
                last = m.capturedEnd();
            }
            if (last > 0)
            {
                out += line.mid(last);
                line = out;
            }
        }

        static const QRegularExpression stageOnlyRe(
            QStringLiteral(R"((?<![A-Za-z0-9_])J(\d{2})(?![A-Za-z0-9_]))"));
        {
            QString out;
            int last = 0;
            auto it = stageOnlyRe.globalMatch(line);
            while (it.hasNext())
            {
                const auto m = it.next();
                out += line.mid(last, m.capturedStart() - last);
                out += QStringLiteral("第%1级开挖").arg(m.captured(1).toInt());
                last = m.capturedEnd();
            }
            if (last > 0)
            {
                out += line.mid(last);
                line = out;
            }
        }

        static const QRegularExpression partPhraseRe(
            QStringLiteral(R"(PART\s+RELEASE\s+ANALYSIS[^\r\n]*)"),
            QRegularExpression::CaseInsensitiveOption);
        line.replace(partPhraseRe, QStringLiteral("吊车梁安装前部分释放"));

        static const QRegularExpression dclPhraseRe(
            QStringLiteral(R"(COMPUTE\s+DIAO-CHE\s+LIANG\s+LOAD)"),
            QRegularExpression::CaseInsensitiveOption);
        line.replace(dclPhraseRe, QStringLiteral("吊车梁安装及自重计算"));
    }
    else if (mode == AnalysisMode::Dam)
    {
        if (trimmed.contains(QStringLiteral("ROCK SELF WEIGHT STRESS FIELD COMPUTATION"), Qt::CaseInsensitive))
            return QStringLiteral("【土石坝】第1步：坝基自重应力场计算");
        if (trimmed.contains(QStringLiteral("COMPUTE SOIL&ROCK-FILL DAM"), Qt::CaseInsensitive))
            return QStringLiteral("【土石坝】生成分期填筑/蓄水荷载");
        if (trimmed.contains(QStringLiteral("COMPUTE SOIL&ROCK-FILL ICE"), Qt::CaseInsensitive))
            return QStringLiteral("【土石坝】生成冰压力荷载");
        if (trimmed.contains(QStringLiteral("SOLVE FOR VIBERATION MODE"), Qt::CaseInsensitive))
            return QStringLiteral("【土石坝】自振模态求解");
    }
    else if (mode == AnalysisMode::Seepage)
    {
        if (trimmed.contains(QStringLiteral("AUTOSEEP"), Qt::CaseInsensitive) &&
            trimmed.contains(QStringLiteral("IKEY.DAT"), Qt::CaseInsensitive))
            return QStringLiteral("【渗流分析】生成控制参数（IKEY.DAT）");
        if (trimmed.contains(QStringLiteral("AUTOSEEP"), Qt::CaseInsensitive) &&
            trimmed.contains(QStringLiteral("COMPUTE DAM"), Qt::CaseInsensitive) &&
            trimmed.contains(QStringLiteral("IIID"), Qt::CaseInsensitive))
            return QStringLiteral("【渗流分析】生成水头边界约束（IIID.DAT）");
        if (trimmed.contains(QStringLiteral("AUTOSEEP"), Qt::CaseInsensitive) &&
            trimmed.contains(QStringLiteral("COMPUTE DAM"), Qt::CaseInsensitive) &&
            trimmed.contains(QStringLiteral("LOAD"), Qt::CaseInsensitive))
            return QStringLiteral("【渗流分析】生成渗流荷载数据");
        if (trimmed.contains(QStringLiteral("CALCULATE GAUSS POINT GRADIANT"), Qt::CaseInsensitive))
            return QStringLiteral("【渗流分析】计算高斯点水力梯度、渗透力与流速");
    }
    else if (mode == AnalysisMode::Slope)
    {
        static const QRegularExpression slopTask2Re(
            QStringLiteral(R"(Z08_AUTOSLOP\s+TASK\s+2)"),
            QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression slopTask3Re(
            QStringLiteral(R"(Z08_AUTOSLOP\s+TASK\s+3)"),
            QRegularExpression::CaseInsensitiveOption);
        line.replace(slopTask2Re, QStringLiteral("边坡逐级开挖（不加固）"));
        line.replace(slopTask3Re, QStringLiteral("边坡逐级开挖（加固）"));

        static const QRegularExpression stageOnlyRe(
            QStringLiteral(R"((?<![A-Za-z0-9_])J(\d{2})(?![A-Za-z0-9_]))"));
        {
            QString out;
            int last = 0;
            auto it = stageOnlyRe.globalMatch(line);
            while (it.hasNext())
            {
                const auto m = it.next();
                out += line.mid(last, m.capturedStart() - last);
                out += QStringLiteral("第%1级开挖").arg(m.captured(1).toInt());
                last = m.capturedEnd();
            }
            if (last > 0)
            {
                out += line.mid(last);
                line = out;
            }
        }
    }
    else if (mode == AnalysisMode::GeneralStatic)
    {
        if (trimmed.contains(QStringLiteral("FORM SLOPE STABILITY IKEY.DAT"), Qt::CaseInsensitive))
            return QStringLiteral("【通用静力】生成求解控制参数（IKEY.DAT）");
        if (trimmed.contains(QStringLiteral("FORM SLOPE STABILITY LOAD"), Qt::CaseInsensitive))
            return QStringLiteral("【通用静力】生成外部静力荷载");
    }

    // 5) 键值字段映射：严格单词边界 + 负向前瞻 (?!=) 避开网格检查中的 ISTEP==1..17；
    //    HG / IFHG 严格映射为“迭代结束标志”，绝不将 =1 直接映射为“已收敛”！
    const QString nstepLabel =
        (mode == AnalysisMode::CaveExcavation) ? QStringLiteral("本级总荷载步数=")
        : (mode == AnalysisMode::Seepage)      ? QStringLiteral("总计算步数=")
                                               : QStringLiteral("总荷载步数=");
    const QString istepLabel =
        (mode == AnalysisMode::Seepage) ? QStringLiteral("当前计算步=")
                                        : QStringLiteral("当前荷载步=");

    static const QRegularExpression icaseRe(QStringLiteral(R"((?<![A-Za-z0-9_])ICASE\s*=(?!=)\s*)"));
    static const QRegularExpression nstepRe(QStringLiteral(R"((?<![A-Za-z0-9_])NSTEP\s*=(?!=)\s*)"));
    static const QRegularExpression istepRe(QStringLiteral(R"((?<![A-Za-z0-9_])ISTEP\s*=(?!=)\s*)"));
    static const QRegularExpression itRe(QStringLiteral(R"((?<![A-Za-z0-9_])IT\s*=(?!=)\s*)"));
    static const QRegularExpression loopRe(QStringLiteral(R"((?<![A-Za-z0-9_])LOOP\s*=(?!=)\s*)"));
    static const QRegularExpression erRe(QStringLiteral(R"((?<![A-Za-z0-9_])ER\s*=(?!=)\s*)"));
    static const QRegularExpression fmaxRe(QStringLiteral(R"((?<![A-Za-z0-9_])Fmax\s*=(?!=)\s*)"),
                                           QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression hgRe(QStringLiteral(R"((?<![A-Za-z0-9_])HG\s*=(?!=)\s*)"));
    static const QRegularExpression ptotRe(QStringLiteral(R"((?<![A-Za-z0-9_])ptot\s*=(?!=)\s*)"),
                                           QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression jdMaxRe(QStringLiteral(R"((?<![A-Za-z0-9_])JD_MAX\s*=(?!=)\s*)"));
    static const QRegularExpression maxValUrRe(QStringLiteral(R"((?<![A-Za-z0-9_])MAXVAL_UR\s*=(?!=)\s*)"));
    static const QRegularExpression neqRe(QStringLiteral(R"((?<![A-Za-z0-9_])NEQ\s*=(?!=)\s*)"));

    // 渗流专属自由面迭代字段（CAE13.f90:6399）
    static const QRegularExpression seepTolRe(QStringLiteral(R"((?<![A-Za-z0-9_])tol\s*=(?!=)\s*)"));
    static const QRegularExpression seepErrRe(QStringLiteral(R"((?<![A-Za-z0-9_])ERR\s*=(?!=)\s*)"));
    static const QRegularExpression seepIfhgRe(QStringLiteral(R"((?<![A-Za-z0-9_])IFHG\s*=(?!=)\s*)"));
    static const QRegularExpression seepMinErrRe(QStringLiteral(R"((?<![A-Za-z0-9_])WUERR_MIN\s*=(?!=)\s*)"));
    static const QRegularExpression tdtRe(QStringLiteral(R"((?<![A-Za-z0-9_])TDT\s*=(?!=)\s*)"));
    static const QRegularExpression slopeFsRe(QStringLiteral(R"((?<![A-Za-z0-9_])FS\s*=(?!=)\s*)"));

    line.replace(icaseRe, QStringLiteral("当前计算工况="));
    line.replace(nstepRe, nstepLabel);
    line.replace(istepRe, istepLabel);
    line.replace(itRe, QStringLiteral("当前迭代次数="));
    line.replace(loopRe, QStringLiteral("当前迭代次数="));
    line.replace(erRe, QStringLiteral("相对位移迭代误差="));
    line.replace(hgRe, QStringLiteral("迭代结束标志="));
    line.replace(jdMaxRe, QStringLiteral("最大位移对应节点="));
    line.replace(maxValUrRe, QStringLiteral("最大位移分量绝对值="));
    line.replace(neqRe, QStringLiteral("方程自由度数量="));

    // 线弹性地应力分析与渗流分析不重点展开 Fmax；弹塑性力学分析映射为“最大屈服函数相关指标=”
    if (mode != AnalysisMode::GeoStress && mode != AnalysisMode::Seepage)
        line.replace(fmaxRe, QStringLiteral("最大屈服函数相关指标="));

    // ptot 仅在洞室开挖表示“累计荷载释放比例”；地应力回归保留原始 ptot 字段；其余力学分析为“累计加载比例”
    if (mode == AnalysisMode::CaveExcavation)
        line.replace(ptotRe, QStringLiteral("累计荷载释放比例="));
    else if (mode == AnalysisMode::Dam || mode == AnalysisMode::Slope ||
             mode == AnalysisMode::GeneralStatic)
        line.replace(ptotRe, QStringLiteral("累计加载比例="));

    if (mode == AnalysisMode::Seepage)
    {
        line.replace(seepTolRe, QStringLiteral("收敛容差="));
        line.replace(seepErrRe, QStringLiteral("当前误差="));
        line.replace(seepIfhgRe, QStringLiteral("迭代结束标志="));
        line.replace(seepMinErrRe, QStringLiteral("历史最小误差="));
        line.replace(tdtRe, QStringLiteral("当前时刻="));
    }
    else if (mode == AnalysisMode::Slope)
    {
        line.replace(slopeFsRe, QStringLiteral("折减系数="));
    }

    // 独立出现的列名字段（严格词边界）
    static const QRegularExpression standaloneMaxValRe(
        QStringLiteral(R"((?<![A-Za-z0-9_])MAXVAL_UR(?![A-Za-z0-9_]))"));
    static const QRegularExpression standaloneJdMaxRe(
        QStringLiteral(R"((?<![A-Za-z0-9_])JD_MAX(?![A-Za-z0-9_]))"));
    line.replace(standaloneMaxValRe, QStringLiteral("最大位移分量绝对值"));
    line.replace(standaloneJdMaxRe, QStringLiteral("最大位移对应节点"));

    return line.trimmed();
}

} // namespace SolverLogFormatter

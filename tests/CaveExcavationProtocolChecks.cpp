#include "plugins/Base_Solver/CaveExcavationProtocol.h"
#include "plugins/Base_Solver/SolverLogFormatter.h"
#include "plugins/Base_Solver/SolverMeshProtocol.h"
#include <QCoreApplication>
#include <QHash>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>

static void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

static QByteArray read(const QString& path)
{
    QFile f(path);
    require(f.open(QIODevice::ReadOnly), "read failed");
    return f.readAll();
}

static void write(const QString& path, const QByteArray& data)
{
    QFile f(path);
    require(f.open(QIODevice::WriteOnly) && f.write(data) == data.size(), "write failed");
}

static void rewriteFaces(const QDir& input)
{
    const auto split = [](const QString& line) {
        return line.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    };
    const auto mesh = QString::fromLocal8Bit(read(input.filePath("IIIN.DAT"))).split('\n');
    const auto header = split(mesh[0]);
    const int start = 2 + header[0].toInt();
    const int count = header[2].toInt();
    const int nodeCount = header[3].toInt();
    QHash<int, int> layers;
    for (int i = start; i < start + count; ++i)
    {
        const auto row = split(mesh[i]);
        layers.insert(row[0].toInt(), row[nodeCount + 3].toInt());
    }
    for (const QString& name : input.entryList({"IIJX_E*.DAT", "IIJX_T*.DAT"}, QDir::Files))
    {
        const auto lines = QString::fromLocal8Bit(read(input.filePath(name))).split('\n');
        const auto header = split(lines[0]);
        const int count = header[0].toInt();
        const int nodes = header[1].toInt() - 2;
        QString text;
        QTextStream out(&text);
        out << lines[0] << "\nKJX KE1 ILAY NODES JAT\n";
        for (int i = 0; i < count; ++i)
        {
            const auto row = split(lines[i + 2]);
            const int element = row[1].toInt();
            require(layers.contains(element) && layers[element] < 0, "invalid excavation layer");
            QVector<int> ids;
            for (int n = 0; n < nodes; ++n)
                ids.append(row[n + 3].toInt());
            CaveExcavationProtocol::writeFace(out, i + 1, element, layers[element], ids,
                                               row.value(nodes + 3).toInt());
        }
        write(input.filePath(name), text.toLocal8Bit());
    }
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try
    {
        require(CaveExcavationProtocol::dynamicStateSubdirectory(false,false,true,false,2,false)=="CASE01EXCA/E02","dynamic state must be the final excavation stage");
        require(CaveExcavationProtocol::dynamicStateSubdirectory(false,true,true,true,3,true)=="CASE01JACA/J03","final crane stage directory precedes dynamics");
        require(CaveExcavationProtocol::dynamicStateSubdirectory(true,true,true,true,2,true)=="CASE01LINE","lining is the last static task");
        require(CaveExcavationProtocol::dynamicStateSubdirectory(false,false,false,false,1,false)=="CASE01EALL","whole excavation result");

        // Verify analysis-mode-aware solver log mapping (IAUTO=5/6/3/4/8 + strict HG != "已收敛")
        {
            using Mode = SolverLogFormatter::AnalysisMode;

            // 1) IKEY.DAT PART 5~9 must never be mis-replaced as crane beam stage
            const QString ichage1 = SolverLogFormatter::formatLine(
                QStringLiteral("----ICHAGE1 :CHANGE OF ELEMENT ATTRIBUTES-------------------------------PART 5"),
                Mode::GeoStress);
            const QString ichage2 = SolverLogFormatter::formatLine(
                QStringLiteral("----ICHAGE2 :INITIAL STRESS MODIFICATION -------------------------------PART 6"),
                Mode::CaveExcavation);
            const QString ichage4 = SolverLogFormatter::formatLine(
                QStringLiteral("----ICHAGE4 :ROU MODIFICATION            -------------------------------PART 8"),
                Mode::GeoStress);
            const QString ichage5 = SolverLogFormatter::formatLine(
                QStringLiteral("----ICHAGE5 :IBUCK MODIFICATION          -------------------------------PART 9"),
                Mode::GeoStress);
            require(ichage1 == QStringLiteral("修改单元属性（ICHAGE1）") &&
                        ichage2 == QStringLiteral("修正初始应力（ICHAGE2）") &&
                        ichage4 == QStringLiteral("修正材料密度（ICHAGE4）") &&
                        ichage5 == QStringLiteral("修正材料本构类型（ICHAGE5）") &&
                        !ichage1.contains(QStringLiteral("吊车梁")) &&
                        !ichage2.contains(QStringLiteral("吊车梁")),
                    "ICHAGE PART 5~9 mapped accurately without crane beam false positive");

            // 2) Post-loop trace node output (ISTEP=NSTEP+1) must not look like entering load step 2
            const QString traceLine = SolverLogFormatter::formatLine(
                QStringLiteral("ISTEP=  2 jd=     1  UR=  1.2340E-03  -2.3450E-03   3.4560E-03"),
                Mode::GeoStress);
            require(traceLine.contains(QStringLiteral("追踪节点位移")) &&
                        !traceLine.contains(QStringLiteral("当前荷载步")),
                    "post-loop trace node ISTEP=2 must not be mapped as current load step");

            // 3) CaveExcavation (IAUTO=5)
            const QString caveIter = SolverLogFormatter::formatLine(
                QStringLiteral("  ISTEP=   1 IT=   2 FS=1.0000 Fmax= 1.2345E+05 ER= 1.2345E-03 HG=1"),
                Mode::CaveExcavation);
            require(caveIter.contains(QStringLiteral("当前荷载步=1")) &&
                        caveIter.contains(QStringLiteral("当前迭代次数=2")) &&
                        caveIter.contains(QStringLiteral("最大屈服函数相关指标=1.2345E+05")) &&
                        caveIter.contains(QStringLiteral("相对位移迭代误差=1.2345E-03")) &&
                        caveIter.contains(QStringLiteral("迭代结束标志=1")) &&
                        !caveIter.contains(QStringLiteral("已收敛")),
                    "CaveExcavation iteration line mapped cleanly");

            const QString caveHdr = SolverLogFormatter::formatLine(
                QStringLiteral("  NSTEP    ISTEP  LOOP        SRF            ptot      JD_MAX       UX            UY            UZ          MAXVAL_UR"),
                Mode::CaveExcavation);
            require(caveHdr.contains(QStringLiteral("本级总荷载步数")) &&
                        caveHdr.contains(QStringLiteral("累计荷载释放比例")),
                    "CaveExcavation summary header mapped");

            const QString taskLine = SolverLogFormatter::formatLine(
                QStringLiteral("!!--Z05_AUTOCAVE TASK 4: 逐级开挖成洞，  加固 ICASE= 1"),
                Mode::CaveExcavation);
            require(taskLine.contains(QStringLiteral("逐级开挖加固")) &&
                        taskLine.contains(QStringLiteral("当前计算工况=1")),
                    "TASK 4 and ICASE mapped");

            const QString stageLine = SolverLogFormatter::formatLine(
                QStringLiteral("DIR_THIS=C:\\case\\J01\\ -> C:\\case\\J02\\"),
                Mode::CaveExcavation);
            require(stageLine.contains(QStringLiteral("第1级开挖")) &&
                        stageLine.contains(QStringLiteral("第2级开挖")),
                    "J01/J02 mapped");

            const QString cranePart = SolverLogFormatter::formatLine(
                QStringLiteral("DIR_THIS=C:\\case\\J04PART\\"),
                Mode::CaveExcavation);
            require(cranePart.contains(QStringLiteral("第4级开挖：吊车梁安装前部分释放")),
                    "J04PART mapped");
            const QString craneDcl = SolverLogFormatter::formatLine(
                QStringLiteral("DIR_THIS=C:\\case\\J04DCL\\"),
                Mode::CaveExcavation);
            require(craneDcl.contains(QStringLiteral("第4级开挖：吊车梁安装及自重计算")),
                    "J04DCL mapped");

            // 4) GeoStress regression (IAUTO=6)
            const QString geosIface0 = SolverLogFormatter::formatLine(
                QStringLiteral("--------IFACE=           0  NFA_GEO=           2"),
                Mode::GeoStress);
            const QString geosIface1 = SolverLogFormatter::formatLine(
                QStringLiteral("--------IFACE=           1  NFA_GEO=           2"),
                Mode::GeoStress);
            require(geosIface0.contains(QStringLiteral("自重应力场")) &&
                        geosIface1.contains(QStringLiteral("侧立面 1 应力场")),
                    "GeoStress IFACE phase lines mapped");

            const QString geosHdr = SolverLogFormatter::formatLine(
                QStringLiteral("  NSTEP    ISTEP  LOOP        SRF            ptot      JD_MAX       UX            UY            UZ          MAXVAL_UR"),
                Mode::GeoStress);
            require(geosHdr.contains(QStringLiteral("总荷载步数")) &&
                        !geosHdr.contains(QStringLiteral("本级总荷载步数")) &&
                        geosHdr.contains(QStringLiteral("ptot")) &&
                        !geosHdr.contains(QStringLiteral("释放")),
                    "GeoStress header keeps ptot and avoids stage/release wording");

            const QString geosIter = SolverLogFormatter::formatLine(
                QStringLiteral("  ISTEP=   1 IT=   1 FS=1.0000 Fmax= 0.0000E+00 ER= 0.0000E+00 HG=1"),
                Mode::GeoStress);
            require(!geosIter.contains(QStringLiteral("最大屈服函数相关指标")) &&
                        geosIter.contains(QStringLiteral("Fmax=")),
                    "GeoStress linear-elastic iteration does not emphasize yield function Fmax");

            // 5) Seepage (IAUTO=4) and identifier safety
            const QString seepIter = SolverLogFormatter::formatLine(
                QStringLiteral(" IT=   3 tol= 1.0000E-04 ERR= 5.2000E-05 IFHG=1 WUERR_MIN= 5.2000E-05 IPOS=   3"),
                Mode::Seepage);
            require(seepIter.contains(QStringLiteral("当前迭代次数=3")) &&
                        seepIter.contains(QStringLiteral("收敛容差=1.0000E-04")) &&
                        seepIter.contains(QStringLiteral("迭代结束标志=1")) &&
                        !seepIter.contains(QStringLiteral("已收敛")),
                    "Seepage free-surface iteration mapped cleanly");

            const QString neqLine = SolverLogFormatter::formatLine(
                QStringLiteral("NEQ= 123456 NWK= 999999 NLAYER=1 ITER=100 IFHG=1"),
                Mode::CaveExcavation);
            require(neqLine.contains(QStringLiteral("方程自由度数量=123456")) &&
                        neqLine.contains(QStringLiteral("NLAYER=1")) &&
                        neqLine.contains(QStringLiteral("ITER=100")) &&
                        neqLine.contains(QStringLiteral("IFHG=1")),
                    "NEQ mapped without corrupting NLAYER/ITER/IFHG");

            require(SolverLogFormatter::modeFromAnalysis(
                        QStringLiteral("CaveExcavationAnalysis"), QStringLiteral("地应力回归分析")) == Mode::GeoStress,
                    "GeoStress under CaveExcavation resolves to GeoStress mode");
        }
        const auto args = app.arguments();
        if (args.size() == 3 && args[1] == "--rewrite-faces")
        {
            rewriteFaces(QDir(args[2]));
            return 0;
        }
        if (args.size() == 5 && args[1] == "--prepare-elements")
        {
            QString error;
            if (!CaveExcavationProtocol::prepareElementInputs(
                    QDir(args[2]), QDir(args[3]), args[4].toInt(), &error))
                throw std::runtime_error(error.toStdString());
            return 0;
        }
        for (const QVector<int>& nodes : {QVector<int>{146, 178}, QVector<int>{4, 7, 9},
                                         QVector<int>{4, 7, 9, 12}})
        {
            QString record;
            QTextStream out(&record);
            CaveExcavationProtocol::writeFace(out, 1, 3, -2, nodes, 0);
            const auto fields = record.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
            require(fields[2] == "-2" && fields.size() == nodes.size() + 4,
                    "face association must contain negative layer");
            for (int i = 0; i < nodes.size(); ++i)
                require(fields[i + 3].toInt() == nodes[i], "face orientation changed");
        }
        QTemporaryDir dir;
        QDir root(dir.path()), input(root.filePath("input"));
        require(root.mkpath("input"), "mkdir failed");
        QString error;
        require(!CaveExcavationProtocol::prepareElementInputs(input, root, 3, &error),
                "missing list must fail");
        const QString name = "IIKE_T01-03.DAT";
        write(input.filePath(name), "2 NUMKE\n3 1\n6 2\n");
        require(CaveExcavationProtocol::prepareElementInputs(input, root, 3, &error),
                "initial staging failed");
        write(root.filePath("CASE01EALL/IIDISP.TXT"), "existing-result");
        write(input.filePath(name), "1 NUMKE\n9 1\n");
        require(CaveExcavationProtocol::prepareElementInputs(input, root, 3, &error),
                "repeated staging failed");
        for (const QString& task : {QString("CASE01EALL"), QString("CASE01JALL")})
        {
            require(read(root.filePath(task + '/' + name)) == read(input.filePath(name)),
                    "stale canonical list");
            require(QFile::exists(root.filePath(task + "/FLAG_DIR.DAT")), "missing NEWDIR flag");
        }
        require(read(input.filePath(name + ".DAT")) == read(input.filePath(name)), "stale alias");
        require(read(root.filePath("CASE01EALL/IIDISP.TXT")) == "existing-result",
                "staging modified result");
        std::cout << "PASS: face protocol, repeatable legacy element staging\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

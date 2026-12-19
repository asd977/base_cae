#include "plugins/Base_Solver/CaveExcavationProtocol.h"
#include "plugins/Base_Solver/SolverLogFormatter.h"
#include "plugins/Base_Solver/SolverMeshProtocol.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QHash>
#include <QMap>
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

        // Verify BoundaryTopology: free-face exclusion, degenerate-face deduplication,
        // and multi-stage prior-excavated interface exclusion (3D + 2D)
        {
            using Topo = CaveExcavationProtocol::BoundaryTopology;

            // 1) 3D collapsed-hex wedge vs tet/pyramid + unshared free/slit faces
            Topo topo3d(3);
            // Excavated elem 1 (collapsed hex wedge [0,1,2,2, 3,4,5,5]):
            //  - shared with excavated elem 2 via collapsed triangle (3,4,5,5)
            //  - shared with retained elem 3 via collapsed triangle (0,2,2,1)
            //  - collapsed zero-area edge face (2,5,5,2) -> must be dropped
            //  - unshared free quad faces (0,1,4,3), (1,2,5,4), (0,3,5,2) -> must be dropped
            topo3d.addElementFace(1, {0, 2, 2, 1}); // retained interface (collapsed tri)
            topo3d.addElementFace(1, {3, 4, 5, 5}); // internal face with elem 2 (collapsed tri)
            topo3d.addElementFace(1, {2, 5, 5, 2}); // zero-area collapsed edge face
            topo3d.addElementFace(1, {0, 1, 4, 3}); // free outer face
            topo3d.addElementFace(1, {1, 2, 5, 4}); // free outer face
            topo3d.addElementFace(1, {0, 3, 5, 2}); // free outer face

            // Excavated elem 2 (3-node tet sharing triangle (3,5,4) with elem 1 + collapsed apex)
            topo3d.addElementFace(2, {3, 5, 4});    // matches elem 1's (3,4,5,5)
            topo3d.addElementFace(2, {3, 4, 6});    // unshared slit face
            topo3d.addElementFace(2, {4, 5, 6});    // shared with retained elem 4
            topo3d.addElementFace(2, {5, 3, 6});    // unshared slit face
            topo3d.addElementFace(2, {6, 6, 6, 6}); // zero-area collapsed apex

            // Retained elem 3 (3-node tet sharing (0,1,2) with elem 1)
            topo3d.addElementFace(3, {0, 1, 2});
            topo3d.addElementFace(3, {0, 1, 7});
            topo3d.addElementFace(3, {1, 2, 7});
            topo3d.addElementFace(3, {2, 0, 7});

            // Retained elem 4 (3-node tet sharing (4,6,5) with elem 2)
            topo3d.addElementFace(4, {4, 6, 5});
            topo3d.addElementFace(4, {4, 5, 8});
            topo3d.addElementFace(4, {5, 6, 8});
            topo3d.addElementFace(4, {6, 4, 8});

            const auto faces12 = topo3d.extractInterfaceFaces({1, 2}, {1, 2});
            require(faces12.size() == 2,
                    "3D collapsed-hex/tet excavation must emit exactly 2 retained interface faces");
            require(faces12[0].element == 1 &&
                        faces12[0].pointIds == QVector<qint64>({0, 2, 1}),
                    "collapsed-hex retained triangle keeps exact 3-node orientation without duplicate");
            require(faces12[1].element == 2 &&
                        faces12[1].pointIds == QVector<qint64>({4, 5, 6}),
                    "second excavated element emits only its retained interface face");

            // 2) 3D multi-stage excavation: E02-02 must exclude already-excavated E01 interface
            //    and free faces, keeping only the interface with still-retained elem 30.
            Topo stages3d(3);
            auto addCubeFaces = [&](int ke, qint64 z0, qint64 z1) {
                const qint64 a = z0 * 4 + 0, b = z0 * 4 + 1, c = z0 * 4 + 2, d = z0 * 4 + 3;
                const qint64 e = z1 * 4 + 0, f = z1 * 4 + 1, g = z1 * 4 + 2, h = z1 * 4 + 3;
                stages3d.addElementFace(ke, {a, d, c, b}); // bottom
                stages3d.addElementFace(ke, {e, f, g, h}); // top
                stages3d.addElementFace(ke, {a, b, f, e});
                stages3d.addElementFace(ke, {b, c, g, f});
                stages3d.addElementFace(ke, {c, d, h, g});
                stages3d.addElementFace(ke, {d, a, e, h});
            };
            addCubeFaces(10, 0, 1); // stage -1
            addCubeFaces(20, 1, 2); // stage -2
            addCubeFaces(30, 2, 3); // retained rock

            const auto e01 = stages3d.extractInterfaceFaces({10}, {10});
            require(e01.size() == 1 && e01[0].element == 10 &&
                        e01[0].pointIds == QVector<qint64>({4, 5, 6, 7}),
                    "E01-01 emits only interface with stage-2 rock, excluding 5 free outer faces");

            const auto e02 = stages3d.extractInterfaceFaces({20}, {10, 20});
            require(e02.size() == 1 && e02[0].element == 20 &&
                        e02[0].pointIds == QVector<qint64>({8, 9, 10, 11}),
                    "E02-02 excludes already-excavated stage-1 face and outer free faces");

            const auto t01_02 = stages3d.extractInterfaceFaces({10, 20}, {10, 20});
            require(t01_02.size() == 1 && t01_02[0].element == 20 &&
                        t01_02[0].pointIds == QVector<qint64>({8, 9, 10, 11}),
                    "T01-02 emits only cumulative retained interface face");

            // 3) 2D edges: collapsed edge (c,c) discarded, free outer edges excluded,
            //    and stage-2 excludes already-excavated stage-1 edge.
            Topo topo2d(2);
            // elem 1 (stage -1): collapsed quad [0, 1, 2, 2]
            topo2d.addElementFace(1, {0, 1});
            topo2d.addElementFace(1, {1, 2}); // shared with elem 2
            topo2d.addElementFace(1, {2, 2}); // degenerate collapsed edge -> dropped
            topo2d.addElementFace(1, {2, 0});
            // elem 2 (stage -2): triangle [1, 3, 2]
            topo2d.addElementFace(2, {1, 3});
            topo2d.addElementFace(2, {3, 2}); // shared with retained elem 3
            topo2d.addElementFace(2, {2, 1}); // shared with elem 1
            // elem 3 (retained): triangle [2, 3, 4]
            topo2d.addElementFace(3, {2, 3});
            topo2d.addElementFace(3, {3, 4});
            topo2d.addElementFace(3, {4, 2});

            const auto e01_2d = topo2d.extractInterfaceFaces({1}, {1});
            require(e01_2d.size() == 1 && e01_2d[0].element == 1 &&
                        e01_2d[0].pointIds == QVector<qint64>({1, 2}),
                    "2D E01 emits only shared interface edge, dropping collapsed and free edges");

            const auto e02_2d = topo2d.extractInterfaceFaces({2}, {1, 2});
            require(e02_2d.size() == 1 && e02_2d[0].element == 2 &&
                        e02_2d[0].pointIds == QVector<qint64>({3, 2}),
                    "2D E02 excludes already-excavated edge and free edges");
        }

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
        if (args.size() == 3 && args[1] == "--check-iiin")
        {
            QFile file(args[2]);
            require(file.open(QIODevice::ReadOnly | QIODevice::Text), "open IIIN.DAT failed");
            QTextStream in(&file);
            int numnp = 0, madim = 0, nelemt = 0, manod = 0, matma = 0;
            in >> numnp >> madim >> nelemt >> manod >> matma;
            in.readLine();
            in.readLine();
            for (int i = 0; i < numnp; ++i)
                in.readLine();

            QElapsedTimer timer;
            timer.start();
            CaveExcavationProtocol::BoundaryTopology topo(madim);
            QMap<int, QVector<int>> stageElems;
            constexpr int hexFaces[6][4] = {
                {0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4},
                {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}
            };
            QVector<qint64> nodes(manod);
            for (int i = 0; i < nelemt; ++i)
            {
                int ke = 0, ketype = 0, matype = 0, ilay = 0;
                in >> ke;
                for (int j = 0; j < manod; ++j)
                    in >> nodes[j];
                in >> ketype >> matype >> ilay;
                in.readLine();
                if (ketype == 1 || ketype == 2 || ketype == 10 || ketype == 21)
                    continue;
                if (madim == 3 && manod >= 8)
                {
                    for (int f = 0; f < 6; ++f)
                    {
                        qint64 fpts[4] = {
                            nodes[hexFaces[f][0]], nodes[hexFaces[f][1]],
                            nodes[hexFaces[f][2]], nodes[hexFaces[f][3]]
                        };
                        topo.addElementFace(ke, fpts, 4);
                    }
                }
                if (ilay < 0)
                    stageElems[-ilay].push_back(ke);
            }
            const qint64 buildMs = timer.elapsed();

            QSet<int> cumulative;
            for (auto it = stageElems.cbegin(); it != stageElems.cend(); ++it)
            {
                const int stage = it.key();
                const QVector<int>& e = it.value();
                for (int ke : e)
                    cumulative.insert(ke);
                QVector<int> t = cumulative.values().toVector();
                std::sort(t.begin(), t.end());

                const auto eFaces = topo.extractInterfaceFaces(e, cumulative);
                const auto tFaces = topo.extractInterfaceFaces(t, cumulative);
                require(!eFaces.isEmpty() && !tFaces.isEmpty(), "stage interface must be non-empty");
                for (const auto& face : eFaces)
                {
                    require(face.pointIds.size() >= 3 && face.pointIds.size() <= 4, "valid face node count");
                    QSet<qint64> uniq(face.pointIds.begin(), face.pointIds.end());
                    require(uniq.size() == face.pointIds.size(), "no duplicate vertices before padding");
                }
                std::cout << "Stage -" << stage << ": E=" << eFaces.size()
                          << " T=" << tFaces.size();
                if (stage == 1)
                {
                    int node63527Count = 0;
                    int node68694Count = 0;
                    for (const auto& face : eFaces)
                    {
                        if (face.pointIds.contains(63527))
                            ++node63527Count;
                        if (face.pointIds.contains(68694))
                            ++node68694Count;
                    }
                    std::cout << " (node63527=" << node63527Count
                              << ", node68694=" << node68694Count << ")";
                }
                std::cout << "\n";
            }
            std::cout << "PASS: IIIN topology check finished in " << timer.elapsed()
                      << " ms (build=" << buildMs << " ms)\n";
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

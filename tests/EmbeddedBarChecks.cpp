#include "../plugins/Base_Solver/CaveBoltRepair.h"
#include <QCoreApplication>
#include <QTemporaryFile>
#include <iostream>
#include <stdexcept>

using namespace EmbeddedBar;

static void check(bool pass, const char* what)
{
    if (!pass)
        throw std::runtime_error(what);
}

static void unitCases()
{
    const Host cube{{{0,0,0},{2,0,0},{2,4,0},{0,4,0},
                     {0,0,8},{2,0,8},{2,4,8},{0,4,8}}};
    auto point = locate(cube, 3, {0.25, 3, 3});
    check(point.accepted() && std::abs(point.rst[0]+0.75)<1.e-9 &&
          std::abs(point.rst[1]-0.5)<1.e-9 && std::abs(point.rst[2]+0.25)<1.e-9, "3D axes");
    point = locate(cube, 2, {0.25, 3, 0});
    check(point.accepted() && std::abs(point.rst[0]+0.75)<1.e-9 &&
          std::abs(point.rst[1]-0.5)<1.e-9, "2D axes");
    check(!locate(cube, 3, {2.1, 1, 1}).accepted(), "outside tolerance");
    check(locate(cube, 3, {2.005, 1, 1}).accepted(), "near boundary");
    const Host wedge{{cube[0],cube[1],cube[2],cube[2],cube[4],cube[5],cube[6],cube[6]}};
    const Host tet{{cube[0],cube[1],cube[2],cube[2],cube[4],cube[4],cube[4],cube[4]}};
    for (const auto& cell : {wedge, tet})
    {
        const auto attachment = locate(cell, 3, {1.2,0.8,1});
        check(attachment.error2 < 1.e-15, "collapsed cell");
    }
    const Host rock{{{91.2341,-5.3611,2280.3486},{85.0484,-7.8039,2284.6116},
        {87.7334,-8.2455,2278.4849},{87.7334,-8.2455,2278.4849},
        {93.7552,-5.1001,2280.4805},{87.1776,-7.8039,2284.6227},
        {90.902,-7.608,2278.9677},{90.902,-7.608,2278.9677}}};
    const auto anchor = locate(rock, 3, {92.67,-5.87608,2280.07395});
    check(anchor.error2 < 1.e-15 && std::abs(anchor.rst[0]+0.9697274)<1.e-6 &&
          std::abs(anchor.rst[1]+0.4254686)<1.e-6 &&
          std::abs(anchor.rst[2]-0.8559955)<1.e-6, "201152 endpoint");
}

static void bindingCases()
{
    QTemporaryFile file;
    check(file.open(), "temporary IIIN");
    // The two cells share the x=1 face. The first one is scheduled for removal.
    file.write("6 2 2 4 3\n3 2\n0 0 1\n1 0 2\n1 1 3\n0 1 4\n2 0 5\n2 1 6\n"
               "1 1 2 3 4 3 3 -1\n2 2 5 6 3 3 41 1\n");
    file.close();
    Mesh mesh;
    check(mesh.load(file.fileName(), 2, 2), "read calculation slots");
    HostLookup lookup(mesh);
    lookup.add(1, true);
    lookup.add(2, false);
    lookup.prepare();
    bool removed = false;
    const auto face = lookup.find({1, 0.2, 0}, &removed);
    check(face.element == 2 && !removed, "prefer retained cell on interface");
    check(lookup.find({0.5, 0.5, 0}, &removed).element == 1 && removed,
          "identify excavated host instead of snapping through a void");
    check(!lookup.find({2.1, 0.5, 0}).element, "reject unrelated cell");
    mesh.points.push_back({0.5,0.25,0});
    mesh.points.push_back({1.5,0.25,0});
    mesh.elements.push_back({{7,8},1,72,-1});
    const QMap<int,int> removal{{1,1}};
    const auto scan = CaveBoltRepair::inspect(mesh, removal, 1);
    check(scan.complete && scan.conflicts.size()==1 && scan.conflicts[0].repairable, "repair preview");
    const auto& pending = scan.conflicts[0];
    check(std::abs(pending.proposed[0]-1.0001)<1.e-5 && pending.proposed[1]==0.25 &&
          mesh.points[7][0]==0.5, "preview preserves axis and original mesh");
    mesh.points[7]=pending.proposed;
    check(CaveBoltRepair::inspect(mesh, removal, 1).conflicts.isEmpty(), "recheck");
    mesh.points[7][0]=0.5;
    mesh.elements.push_back({{7,6},1,72,-2});
    const auto shared = CaveBoltRepair::inspect(mesh, removal, 1);
    check(shared.conflicts.size()==1 && !shared.conflicts[0].repairable, "shared node");
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    unitCases();
    bindingCases();
    if (argc == 1)
        return 0;
    Mesh mesh;
    QFile f(app.arguments()[1]);
    check(f.open(QIODevice::ReadOnly), "mesh");
    const auto header = f.readLine().simplified().split(' ');
    check(mesh.load(f.fileName(),header[1].toInt(),header[2].toInt()), "IIIN");
    if (argc > 2)
    {
        QMap<int,int> removal;
        const QSet<int> craneMaterials{22,34,40};
        for (int i=1; i<mesh.elements.size(); ++i)
            if (mesh.elements[i].type!=1 && mesh.elements[i].layer<0 &&
                (!app.arguments().contains("--crane") || !craneMaterials.contains(mesh.elements[i].material)))
                removal.insert(i,-mesh.elements[i].layer);
        const int last = app.arguments()[2].toInt();
        auto scan = CaveBoltRepair::inspect(mesh, removal, last);
        int corrected = 0;
        for (const auto& c : scan.conflicts)
        {
            std::cout<<c.element<<" "<<c.node<<" "<<c.repairable<<" "<<c.length<<" "<<c.movement<<"\n";
            if (c.repairable)
            {
                for (int k=0;k<3;++k)
                    mesh.points[c.node][k]=std::round(c.proposed[k]*1.e5)*1.e-5;
                ++corrected;
            }
        }
        auto again = CaveBoltRepair::inspect(mesh, removal, last);
        std::cout << "checked "<<scan.checked<<" conflicts "<<scan.conflicts.size()<<" fixed "<<corrected
                  << " remaining "<<again.conflicts.size()<<"\n";
        return scan.complete && again.complete && again.conflicts.isEmpty() ? 0 : 1;
    }
    HostLookup index(mesh);
    for (int i=1; i<mesh.elements.size(); ++i)
    {
        const auto& cell = mesh.elements[i];
        if (cell.material > 1 && cell.type != 1)
            index.add(i, cell.layer < 0);
    }
    index.prepare();
    int failed=0, total=0, first=0, badFirst=0, removed=0;
    double peak=0;
    for (int i=1; i<mesh.elements.size(); ++i)
    {
        const auto& bar = mesh.elements[i];
        if (bar.type!=1) continue;
        for (int j=0; j<2; ++j)
        {
            const auto& pt=mesh.points[bar.nodes[j]];
            bool removedHost = false;
            const auto hit=index.find(pt, &removedHost);
            ++total;
            first+=bar.layer==-1;
            if (removedHost || !hit.element)
            {
                if (removedHost)
                    ++removed;
                else
                    ++failed;
                badFirst += bar.layer == -1;
                std::cout << (removedHost ? "excavation " : "missing ") << i << " " << j+1 << " "
                          << bar.layer << " " << bar.nodes[j] << " " << bar.material << " "
                          << hit.element << " " << mesh.elements[hit.element].layer << "\n";
            }
            peak=std::max(peak,std::sqrt(hit.location.error2));
            if (i==201152)
                std::cout<<"201152 "<<hit.element<<" "<<std::sqrt(hit.location.error2)<<"\n";
        }
    }
    std::cout<<"all "<<total<<" failed "<<failed<<" first "<<first<<" firstWithoutRetainedHost "<<badFirst<<" inExcavation "<<removed<<" max "<<peak<<"\n";
    return failed ? 1 : 0;
}

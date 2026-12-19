#pragma once

#include <QFile>
#include <QVector>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace EmbeddedBar
{
using Point = std::array<double, 3>;
using Host = std::array<Point, 8>;
using Matrix = std::array<Point, 3>;
constexpr double snapTolerance = 0.01;

struct Location
{
    Point rst{};
    double error2 = std::numeric_limits<double>::infinity();
    bool accepted() const { return error2 <= snapTolerance * snapTolerance; }
};

// CAE01 shape_fun applies fun_ORDER *after* forming the weights. These signs
// are in final IIIN slot order, including repeated nodes of collapsed cells.
inline Point evaluate(const Host& host, int dim, const Point& rst, Matrix* jacobian = nullptr)
{
    static constexpr int signs[8][3] = {
        {-1,-1,-1},{1,-1,-1},{1,1,-1},{-1,1,-1},
        {-1,-1, 1},{1,-1, 1},{1,1, 1},{-1,1, 1}
    };
    Point result{};
    if (jacobian)
        *jacobian = {};
    for (int i = 0; i < (1 << dim); ++i)
    {
        const auto& sign = signs[i];
        const double r = 0.5 * (1 + sign[0] * rst[0]);
        const double t = 0.5 * (1 + sign[1] * rst[1]);
        const double v = dim == 3 ? 0.5 * (1 + sign[2] * rst[2]) : 1.0;
        for (int k = 0; k < dim; ++k)
        {
            const double x = host[i][k];
            result[k] += x * r * t * v;
            if (jacobian)
            {
                (*jacobian)[k][0] += x * 0.5 * sign[0] * t * v;
                (*jacobian)[k][1] += x * 0.5 * sign[1] * r * v;
                if (dim == 3)
                    (*jacobian)[k][2] += x * 0.5 * sign[2] * r * t;
            }
        }
    }
    return result;
}

inline double norm2(const Point& a)
{
    return a[0]*a[0] + a[1]*a[1] + a[2]*a[2];
}

inline Point cross(const Point& a, const Point& b)
{
    return {a[1]*b[2] - a[2]*b[1], a[2]*b[0] - a[0]*b[2], a[0]*b[1] - a[1]*b[0]};
}

// Solve in coordinates relative to the physical endpoint. Use a bounded
// line search, retrying from other octants for skewed and collapsed hosts.
inline Location locate(Host host, int dim, const Point& target)
{
    Location best;
    for (auto& vertex : host)
        for (int k = 0; k < dim; ++k)
            vertex[k] -= target[k];
    for (int seed = -1; seed < (1 << dim) && best.error2 > 1.e-18; ++seed)
    {
        Point q{};
        if (seed >= 0)
            for (int k = 0; k < dim; ++k)
                q[k] = (seed & (1 << k)) ? 0.75 : -0.75;
        for (int iter = 0; iter < 40; ++iter)
        {
            Matrix jac;
            const Point f = evaluate(host, dim, q, &jac);
            const double error = norm2(f);
            if (error < best.error2)
                best = {q, error};
            if (error <= 1.e-18)
                break;
            // Minimize the physical residual on a face/edge too. A clamped
            // unconstrained Newton step can stop far from the closest point.
            Matrix normal{};
            Point rhs{};
            for (int k = 0; k < dim; ++k)
                for (int i = 0; i < dim; ++i)
                {
                    rhs[i] += jac[k][i] * f[k];
                    for (int j = 0; j < dim; ++j)
                        normal[i][j] += jac[k][i] * jac[k][j];
                }
            const double scale2 = normal[0][0]+normal[1][1]+normal[2][2];
            if (!(scale2 > 0))
                break;
            for (int i = 0; i < 3; ++i)
            {
                if (i >= dim || (std::abs(q[i]) == 1 && q[i] * rhs[i] < 0))
                {
                    for (int j = 0; j < 3; ++j)
                        normal[i][j] = normal[j][i] = 0;
                    normal[i][i] = scale2;
                    rhs[i] = 0;
                }
                else
                    normal[i][i] += scale2 * 1.e-10;
            }
            const Point a = cross(normal[1], normal[2]);
            const Point b = cross(normal[2], normal[0]);
            const Point c = cross(normal[0], normal[1]);
            const double det = normal[0][0]*a[0] + normal[0][1]*a[1] + normal[0][2]*a[2];
            if (!(det > 0))
                break;
            Point step{};
            for (int k = 0; k < dim; ++k)
                step[k] = (a[k]*rhs[0] + b[k]*rhs[1] + c[k]*rhs[2]) / det;
            if (norm2(step) < 1.e-24)
                break;
            bool improved = false;
            for (double scale = 1; scale >= 1.0/64; scale *= 0.5)
            {
                Point trial{};
                for (int k = 0; k < dim; ++k)
                    trial[k] = std::clamp(q[k] - scale * step[k], -1.0, 1.0);
                if (norm2(evaluate(host, dim, trial)) < error)
                {
                    q = trial;
                    improved = true;
                    break;
                }
            }
            if (!improved)
                break;
        }
    }
    return best;
}

// MeshGridIO can reorient cells and restore nonstandard duplicated slots.
// Use the actual calculation file, never infer slot order from a VTK cell.
struct Mesh
{
    struct Element
    {
        std::array<int, 8> nodes{};
        int type = 0;
        int material = 0;
        int layer = 0;
    };
    int dim = 0;
    QVector<Point> points;
    QVector<Element> elements;

    bool load(const QString& path, int dimension, int expectedElements)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return false;
        const auto header = file.readLine().simplified().split(' ');
        const int count = header.value(0).toInt();
        dim = header.value(1).toInt();
        const int n = header.value(2).toInt();
        const int width = header.value(3).toInt();
        if (count < 1 || count == std::numeric_limits<int>::max() || dim != dimension || (dim != 2 && dim != 3) ||
            n != expectedElements || width < 2 || count > file.size())
            return false;
        file.readLine();
        points.resize(count + 1);
        QVector<bool> seen(count + 1, false);
        elements.resize(n + 1);
        for (int i = 0; i < count; ++i)
        {
            const auto row = file.readLine().simplified().split(' ');
            const int id = row.value(dim).toInt();
            if (id < 1 || id > count || seen[id])
                return false;
            seen[id] = true;
            for (int k = 0; k < dim; ++k)
            {
                bool ok = false;
                points[id][k] = row[k].toDouble(&ok);
                if (!ok || !std::isfinite(points[id][k]))
                    return false;
            }
        }
        for (int i = 0; i < n; ++i)
        {
            const auto row = file.readLine().simplified().split(' ');
            const int id = row.value(0).toInt();
            if (id < 1 || id > n || width > row.size()-2 || elements[id].type != 0)
                return false;
            Element& cell = elements[id];
            cell.type = row[width + 1].toInt();
            cell.material = row.value(width + 2).toInt();
            cell.layer = row.value(width + 3).toInt();
            for (int k = 0; k < std::min(width, 8); ++k)
                cell.nodes[k] = row[k + 1].toInt();
        }
        return true;
    }

    bool hostFor(int element, Host& host) const
    {
        if (element <= 0 || element >= elements.size())
            return false;
        const auto& cell = elements[element];
        for (int k = 0; k < (1 << dim); ++k)
        {
            int slot = k;
            if (cell.type == 35)
            {
                constexpr int tet[8] = {0,1,2,2,3,3,3,3};
                slot = tet[k];
            }
            else if (cell.type == 31)
                slot = std::min(k, 2);
            else if (cell.type != (dim == 3 ? 6 : 3))
                return false;
            const int node = cell.nodes[slot];
            if (node <= 0 || node >= points.size())
                return false;
            host[k] = points[node];
        }
        return true;
    }
};

struct Binding
{
    int element = 0;
    Location location;
};

// The bounds and inverse map must both refer to the same exported element.
// A median-split tree keeps lookup local even with very different cell sizes.
class Index
{
    struct Box
    {
        Point lo{}, hi{};
        int id = 0;
        double distance2(const Point& p, int dim) const
        {
            double d = 0;
            for (int k = 0; k < dim; ++k)
            {
                const double delta = p[k] - std::clamp(p[k], lo[k], hi[k]);
                d += delta * delta;
            }
            return d;
        }
        void include(const Point& p)
        {
            for (int k = 0; k < 3; ++k)
            {
                lo[k] = std::min(lo[k], p[k]);
                hi[k] = std::max(hi[k], p[k]);
            }
        }
    };
    struct TreeNode { Box box; int left = -1, right = -1; };
    const Mesh& mesh;
    QVector<Box> boxes;
    QVector<TreeNode> nodes;

    int build(int begin, int end)
    {
        Box bounds = boxes[begin];
        for (int i = begin + 1; i < end; ++i)
        {
            bounds.include(boxes[i].lo);
            bounds.include(boxes[i].hi);
        }
        const int node = nodes.size();
        nodes.push_back({bounds});
        if (end - begin > 12)
        {
            int axis = 0;
            for (int k = 1; k < mesh.dim; ++k)
                if (bounds.hi[k]-bounds.lo[k] > bounds.hi[axis]-bounds.lo[axis])
                    axis = k;
            const int mid = (begin + end) / 2;
            std::nth_element(boxes.begin()+begin, boxes.begin()+mid, boxes.begin()+end,
                [axis](const Box& a, const Box& b) {
                    return a.lo[axis]+a.hi[axis] < b.lo[axis]+b.hi[axis];
                });
            const int left = build(begin, mid);
            const int right = build(mid, end);
            nodes[node].left = left;
            nodes[node].right = right;
        }
        return node;
    }

    void search(int node, int begin, int end, const Point& p, Binding& best) const
    {
        const auto& n = nodes[node];
        const double limit = std::min(best.location.error2, snapTolerance*snapTolerance);
        if (n.box.distance2(p, mesh.dim) > limit)
            return;
        if (n.left >= 0)
        {
            const int mid = (begin + end) / 2;
            search(n.left, begin, mid, p, best);
            search(n.right, mid, end, p, best);
            return;
        }
        for (int i = begin; i < end; ++i)
        {
            const auto& box = boxes[i];
            if (box.distance2(p, mesh.dim) > limit)
                continue;
            Host host{};
            if (!mesh.hostFor(box.id, host))
                continue;
            const auto candidate = locate(host, mesh.dim, p);
            if (candidate.accepted() &&
                (candidate.error2 < best.location.error2 ||
                 (candidate.error2 == best.location.error2 && box.id < best.element)))
                best = {box.id, candidate};
        }
    }

public:
    explicit Index(const Mesh& source) : mesh(source) {}
    void add(int id)
    {
        Host host{};
        if (!mesh.hostFor(id, host))
            return;
        Box b{host[0], host[0], id};
        for (int k = 1; k < (1 << mesh.dim); ++k)
            b.include(host[k]);
        boxes.push_back(b);
    }
    void prepare()
    {
        if (!boxes.isEmpty())
            build(0, boxes.size());
    }
    Binding find(const Point& p) const
    {
        Binding best;
        if (!nodes.isEmpty())
            search(0, 0, boxes.size(), p, best);
        return best;
    }
};

// Retained rock always takes priority. The second index identifies actual
// hosts in scheduled excavation volumes for the existing stage checks.
// Never project through a void onto the remote wall.
class HostLookup
{
    Index retained;
    Index scheduled;
public:
    explicit HostLookup(const Mesh& mesh) : retained(mesh), scheduled(mesh) {}
    void add(int id, bool removed)
    {
        (removed ? scheduled : retained).add(id);
    }
    void prepare()
    {
        retained.prepare();
        scheduled.prepare();
    }
    Binding find(const Point& p, bool* inExcavation = nullptr) const
    {
        const auto first = retained.find(p);
        if (first.element)
        {
            if (inExcavation)
                *inExcavation = false;
            return first;
        }
        auto fallback = scheduled.find(p);
        if (inExcavation)
            *inExcavation = fallback.element != 0;
        return fallback;
    }
};
}

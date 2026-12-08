#pragma once

#include <QVector3D>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <utility>
#include <vector>

#ifdef CAE_HAS_HIGHS
#include <Highs.h>
#endif

namespace SmeshSweepMipSolver
{

struct SweepMipOption
{
    int sourceFace = 0;
    int targetFace = 0;
    double baseScore = 0.0;
    QVector3D direction;
};

struct SweepMipSolid
{
    int solidId = 0;
    double volume = 1.0;
    bool required = false;
    std::vector<SweepMipOption> options;
};

struct SweepMipConflict
{
    int solidIdxA = 0;
    int optIdxA = 0;
    int solidIdxB = 0;
    int optIdxB = 0;
};

struct SweepMipAlignment
{
    int solidIdxA = 0;
    int optIdxA = 0;
    int solidIdxB = 0;
    int optIdxB = 0;
    double dot = 0.0;
};

using SweepMipNoGoodCut = std::vector<std::pair<int, int>>;

struct SweepMipResult
{
    std::map<int, int> chosenOptionBySolidId; // solidId -> option index
    int componentsSolved = 0;
    int mipComponents = 0;
    int optimalComponents = 0;
    int timeLimitComponents = 0;
    int greedyFallbackComponents = 0;
    int cycleCutsAdded = 0;
    bool usedHighs = false;
};

namespace detail
{

struct UnionFind
{
    std::vector<int> parent;
    explicit UnionFind(int n = 0) : parent(std::size_t(n))
    {
        std::iota(parent.begin(), parent.end(), 0);
    }
    int find(int x)
    {
        while (parent[std::size_t(x)] != x) {
            parent[std::size_t(x)] = parent[std::size_t(parent[std::size_t(x)])];
            x = parent[std::size_t(x)];
        }
        return x;
    }
    void unite(int a, int b)
    {
        a = find(a);
        b = find(b);
        if (a != b)
            parent[std::size_t(b)] = a;
    }
};

inline std::vector<std::vector<int>> findAnyDirectedSweepCycle(
    const std::vector<int>& chosenSolidCols,
    const std::vector<int>& chosenSrcFaces,
    const std::vector<int>& chosenDstFaces);

inline void solveComponentGreedyFallback(
    const std::vector<SweepMipSolid>& solids,
    const std::vector<int>& compMembers,
    const std::vector<std::set<std::pair<int, int>>>& conflictAdj,
    const std::vector<std::vector<SweepMipAlignment>>& alignAdj,
    const std::set<std::pair<int, int>>& bannedOptions,
    const std::vector<SweepMipNoGoodCut>& extraNoGoodCuts,
    std::map<int, int>& outChoices)
{
    std::vector<int> globalToLocal(solids.size(), -1);
    for (int li = 0; li < int(compMembers.size()); ++li)
        globalToLocal[std::size_t(compMembers[std::size_t(li)])] = li;

    std::vector<int> chosenOpt(compMembers.size(), -1);
    std::vector<int> chosenCols(compMembers.size(), -1);
    std::vector<int> chosenSrc(compMembers.size(), 0);
    std::vector<int> chosenDst(compMembers.size(), 0);
    std::set<int> undecided;
    for (int li = 0; li < int(compMembers.size()); ++li)
        undecided.insert(li);

    auto isPairConflicting = [&](int gA, int oA, int gB, int oB) -> bool {
        if (gA == gB)
            return oA != oB;
        return conflictAdj[std::size_t(gA)].count({(gB << 10) | oB, oA}) > 0;
    };

    auto wouldViolateNoGood = [&](int gA, int oA) -> bool {
        for (const auto& cut : extraNoGoodCuts) {
            if (cut.empty())
                continue;
            bool inCut = false;
            bool allChosen = true;
            for (const auto& [cg, co] : cut) {
                if (cg == gA && co == oA) {
                    inCut = true;
                    continue;
                }
                if (cg < 0 || cg >= int(solids.size())) {
                    allChosen = false;
                    break;
                }
                const int lj = globalToLocal[std::size_t(cg)];
                if (lj < 0 || chosenOpt[std::size_t(lj)] != co) {
                    allChosen = false;
                    break;
                }
            }
            if (inCut && allChosen)
                return true;
        }
        return false;
    };

    while (!undecided.empty()) {
        int pickLi = -1;
        bool pickReq = false;
        std::vector<int> pickValid;
        std::vector<int> exhausted;
        for (int li : undecided) {
            const int gIdx = compMembers[std::size_t(li)];
            const auto& opts = solids[std::size_t(gIdx)].options;
            std::vector<int> valid;
            for (int k = 0; k < int(opts.size()); ++k) {
                if (bannedOptions.count({gIdx, k}))
                    continue;
                bool ok = true;
                for (int lj = 0; lj < int(compMembers.size()); ++lj) {
                    if (chosenOpt[std::size_t(lj)] < 0)
                        continue;
                    if (isPairConflicting(gIdx, k, compMembers[std::size_t(lj)], chosenOpt[std::size_t(lj)])) {
                        ok = false;
                        break;
                    }
                }
                if (ok && wouldViolateNoGood(gIdx, k))
                    ok = false;
                if (ok) {
                    chosenCols[std::size_t(li)] = k;
                    chosenSrc[std::size_t(li)] = opts[std::size_t(k)].sourceFace;
                    chosenDst[std::size_t(li)] = opts[std::size_t(k)].targetFace;
                    if (!findAnyDirectedSweepCycle(chosenCols, chosenSrc, chosenDst).empty())
                        ok = false;
                    chosenCols[std::size_t(li)] = -1;
                    chosenSrc[std::size_t(li)] = 0;
                    chosenDst[std::size_t(li)] = 0;
                }
                if (ok)
                    valid.push_back(k);
            }
            if (valid.empty()) {
                exhausted.push_back(li);
                continue;
            }
            const bool isReq = solids[std::size_t(gIdx)].required;
            if (pickLi < 0 || (isReq && !pickReq) ||
                (isReq == pickReq && valid.size() < pickValid.size())) {
                pickLi = li;
                pickReq = isReq;
                pickValid = std::move(valid);
            }
        }
        for (int li : exhausted)
            undecided.erase(li);
        if (pickLi < 0)
            break;
        undecided.erase(pickLi);

        const int gPick = compMembers[std::size_t(pickLi)];
        int bestK = pickValid.front();
        double bestScore = -1.0e18;
        for (int k : pickValid) {
            double sc = solids[std::size_t(gPick)].options[std::size_t(k)].baseScore;
            for (const auto& al : alignAdj[std::size_t(gPick)]) {
                const int otherG = (al.solidIdxA == gPick) ? al.solidIdxB : al.solidIdxA;
                const int selfO = (al.solidIdxA == gPick) ? al.optIdxA : al.optIdxB;
                if (selfO == k && globalToLocal[std::size_t(otherG)] >= 0) {
                    const int otherLi = globalToLocal[std::size_t(otherG)];
                    if (chosenOpt[std::size_t(otherLi)] == ((al.solidIdxA == gPick) ? al.optIdxB : al.optIdxA))
                        sc += 50.0 * al.dot;
                }
            }
            if (sc > bestScore) {
                bestScore = sc;
                bestK = k;
            }
        }
        chosenOpt[std::size_t(pickLi)] = bestK;
        chosenCols[std::size_t(pickLi)] = bestK;
        chosenSrc[std::size_t(pickLi)] = solids[std::size_t(gPick)].options[std::size_t(bestK)].sourceFace;
        chosenDst[std::size_t(pickLi)] = solids[std::size_t(gPick)].options[std::size_t(bestK)].targetFace;
        outChoices[solids[std::size_t(gPick)].solidId] = bestK;
    }
}

inline void solveComponentGreedyFallback(
    const std::vector<SweepMipSolid>& solids,
    const std::vector<int>& compMembers,
    const std::vector<std::set<std::pair<int, int>>>& conflictAdj,
    const std::vector<std::vector<SweepMipAlignment>>& alignAdj,
    std::map<int, int>& outChoices)
{
    solveComponentGreedyFallback(solids, compMembers, conflictAdj, alignAdj, {}, {}, outChoices);
}

inline std::vector<std::vector<int>> findAnyDirectedSweepCycle(
    const std::vector<int>& chosenSolidCols,
    const std::vector<int>& chosenSrcFaces,
    const std::vector<int>& chosenDstFaces)
{
    const int n = int(chosenSolidCols.size());
    std::map<int, std::vector<int>> bySrcFace;
    for (int i = 0; i < n; ++i) {
        if (chosenSolidCols[std::size_t(i)] >= 0 && chosenSrcFaces[std::size_t(i)] > 0)
            bySrcFace[chosenSrcFaces[std::size_t(i)]].push_back(i);
    }

    std::vector<int> state(std::size_t(n), 0); // 0=unvisited, 1=on stack, 2=done
    std::vector<int> stack;
    std::vector<int> posInStack(std::size_t(n), -1);
    std::vector<std::vector<int>> cycles;

    auto dfs = [&](auto& self, int u) -> bool {
        state[std::size_t(u)] = 1;
        posInStack[std::size_t(u)] = int(stack.size());
        stack.push_back(u);
        const int dst = chosenDstFaces[std::size_t(u)];
        if (dst > 0) {
            const auto it = bySrcFace.find(dst);
            if (it != bySrcFace.end()) {
                for (int v : it->second) {
                    if (v == u)
                        continue;
                    if (state[std::size_t(v)] == 1) {
                        std::vector<int> cyc;
                        for (int k = posInStack[std::size_t(v)]; k < int(stack.size()); ++k)
                            cyc.push_back(chosenSolidCols[std::size_t(stack[std::size_t(k)])]);
                        if (cyc.size() >= 2) {
                            cycles.push_back(std::move(cyc));
                            return true;
                        }
                    } else if (state[std::size_t(v)] == 0) {
                        if (self(self, v))
                            return true;
                    }
                }
            }
        }
        stack.pop_back();
        posInStack[std::size_t(u)] = -1;
        state[std::size_t(u)] = 2;
        return false;
    };

    for (int i = 0; i < n; ++i) {
        if (chosenSolidCols[std::size_t(i)] >= 0 && state[std::size_t(i)] == 0) {
            if (dfs(dfs, i))
                break;
        }
    }
    return cycles;
}

} // namespace detail

inline SweepMipResult solve(
    const std::vector<SweepMipSolid>& solids,
    const std::vector<SweepMipConflict>& conflicts,
    const std::vector<SweepMipAlignment>& alignments,
    double timeLimitSec = 0.25,
    double totalTimeBudgetSec = 2.0,
    const std::vector<SweepMipNoGoodCut>& extraNoGoodCuts = {},
    const std::function<bool()>& cancelled = {})
{
    SweepMipResult result;
    const int n = int(solids.size());
    if (n <= 0)
        return result;

    const auto startTime = std::chrono::steady_clock::now();
    const double totalBudget = std::max(0.05, totalTimeBudgetSec);

    detail::UnionFind uf(n);
    std::vector<std::set<std::pair<int, int>>> conflictPairLookup(static_cast<std::size_t>(n));
    for (const auto& c : conflicts) {
        if (c.solidIdxA < 0 || c.solidIdxA >= n || c.solidIdxB < 0 || c.solidIdxB >= n || c.solidIdxA == c.solidIdxB)
            continue;
        uf.unite(c.solidIdxA, c.solidIdxB);
        conflictPairLookup[std::size_t(c.solidIdxA)].insert({(c.solidIdxB << 10) | c.optIdxB, c.optIdxA});
        conflictPairLookup[std::size_t(c.solidIdxB)].insert({(c.solidIdxA << 10) | c.optIdxA, c.optIdxB});
    }
    std::vector<std::vector<SweepMipAlignment>> alignAdj(static_cast<std::size_t>(n));
    for (const auto& al : alignments) {
        if (al.solidIdxA < 0 || al.solidIdxA >= n || al.solidIdxB < 0 || al.solidIdxB >= n || al.solidIdxA == al.solidIdxB)
            continue;
        uf.unite(al.solidIdxA, al.solidIdxB);
        alignAdj[std::size_t(al.solidIdxA)].push_back(al);
        alignAdj[std::size_t(al.solidIdxB)].push_back(al);
    }

    std::set<std::pair<int, int>> bannedOptions;
    std::vector<SweepMipNoGoodCut> multiNoGoodCuts;
    for (const auto& cut : extraNoGoodCuts) {
        std::vector<std::pair<int, int>> clean;
        for (const auto& p : cut) {
            if (p.first >= 0 && p.first < n && p.second >= 0 &&
                p.second < int(solids[std::size_t(p.first)].options.size()))
                clean.push_back(p);
        }
        if (clean.empty())
            continue;
        if (clean.size() == 1) {
            bannedOptions.insert(clean.front());
            continue;
        }
        for (std::size_t k = 1; k < clean.size(); ++k)
            uf.unite(clean.front().first, clean[k].first);
        multiNoGoodCuts.push_back(std::move(clean));
    }

    std::map<int, std::vector<int>> components;
    for (int i = 0; i < n; ++i)
        components[uf.find(i)].push_back(i);

    std::vector<int> globalToLocal(std::size_t(n), -1);

    for (const auto& kv : components) {
        if (cancelled && cancelled())
            break;
        const auto& members = kv.second;
        ++result.componentsSolved;
        if (members.size() == 1) {
            const int g = members.front();
            const auto& opts = solids[std::size_t(g)].options;
            if (opts.empty())
                continue;
            int bestK = -1;
            for (int k = 0; k < int(opts.size()); ++k) {
                if (bannedOptions.count({g, k}))
                    continue;
                if (bestK < 0 || opts[std::size_t(k)].baseScore > opts[std::size_t(bestK)].baseScore)
                    bestK = k;
            }
            if (bestK >= 0)
                result.chosenOptionBySolidId[solids[std::size_t(g)].solidId] = bestK;
            continue;
        }

#ifdef CAE_HAS_HIGHS
        const double compElapsedSec = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - startTime).count();
        if (compElapsedSec >= totalBudget - 0.01) {
            ++result.greedyFallbackComponents;
            detail::solveComponentGreedyFallback(
                solids, members, conflictPairLookup, alignAdj, bannedOptions, multiNoGoodCuts,
                result.chosenOptionBySolidId);
            continue;
        }

        ++result.mipComponents;
        const int compSize = int(members.size());
        std::vector<double> vols;
        vols.reserve(members.size());
        for (int g : members) {
            const double v = solids[std::size_t(g)].volume;
            if (std::isfinite(v) && v > 0.0)
                vols.push_back(v);
        }
        double medianVol = 1.0;
        if (!vols.empty()) {
            std::sort(vols.begin(), vols.end());
            medianVol = std::max(1.0e-12, vols[vols.size() / 2]);
        }

        for (int li = 0; li < compSize; ++li)
            globalToLocal[std::size_t(members[std::size_t(li)])] = li;

        double maxBaseSum = 0.0;
        for (int li = 0; li < compSize; ++li) {
            const int g = members[std::size_t(li)];
            const auto& s = solids[std::size_t(g)];
            const double volW = (std::isfinite(s.volume) && s.volume > 0.0)
                ? std::clamp(s.volume / medianVol, 0.25, 40.0)
                : 1.0;
            double bestOptScore = 0.0;
            for (int k = 0; k < int(s.options.size()); ++k) {
                const double clampedScore = std::clamp(s.options[std::size_t(k)].baseScore, -1000.0, 1000.0);
                bestOptScore = std::max(bestOptScore, volW * (100.0 + 0.05 * clampedScore));
            }
            maxBaseSum += bestOptScore;
        }
        double maxAlignSum = 0.0;
        if (compSize <= 64) {
            std::set<std::pair<int, int>> seenAlignSum;
            for (const auto& al : alignments) {
                if (al.dot < 0.90)
                    continue;
                if (al.solidIdxA < 0 || al.solidIdxA >= n || al.solidIdxB < 0 || al.solidIdxB >= n)
                    continue;
                const int lA = globalToLocal[std::size_t(al.solidIdxA)];
                const int lB = globalToLocal[std::size_t(al.solidIdxB)];
                if (lA < 0 || lB < 0 || lA == lB)
                    continue;
                const int lo = std::min(lA, lB), hi = std::max(lA, lB);
                if (!seenAlignSum.insert({lo, hi}).second)
                    continue;
                const double wA = (solids[std::size_t(al.solidIdxA)].volume > 0.0)
                    ? std::clamp(solids[std::size_t(al.solidIdxA)].volume / medianVol, 0.25, 40.0) : 1.0;
                const double wB = (solids[std::size_t(al.solidIdxB)].volume > 0.0)
                    ? std::clamp(solids[std::size_t(al.solidIdxB)].volume / medianVol, 0.25, 40.0) : 1.0;
                maxAlignSum += 0.02 * std::min(wA, wB) * al.dot;
            }
        }
        const double reqPriorityBoost = maxBaseSum + maxAlignSum + 1000.0;

        Highs highs;
        highs.setOptionValue("output_flag", false);
        highs.setOptionValue("threads", 1);
        highs.changeObjectiveSense(ObjSense::kMaximize);

        std::vector<std::vector<int>> colOf(static_cast<std::size_t>(compSize));
        std::vector<std::pair<int, int>> colMeta; // (localSolidIdx, optIdx)

        for (int li = 0; li < compSize; ++li) {
            const int g = members[std::size_t(li)];
            const auto& s = solids[std::size_t(g)];
            const double volW = (std::isfinite(s.volume) && s.volume > 0.0)
                ? std::clamp(s.volume / medianVol, 0.25, 40.0)
                : 1.0;
            const double priorityBoost = s.required ? reqPriorityBoost : 0.0;
            colOf[std::size_t(li)].resize(s.options.size(), -1);
            for (int k = 0; k < int(s.options.size()); ++k) {
                const int col = int(colMeta.size());
                const double clampedScore = std::clamp(s.options[std::size_t(k)].baseScore, -1000.0, 1000.0);
                const double obj = priorityBoost + volW * (100.0 + 0.05 * clampedScore);
                const double ub = bannedOptions.count({g, k}) ? 0.0 : 1.0;
                highs.addCol(obj, 0.0, ub, 0, nullptr, nullptr);
                highs.changeColIntegrality(col, HighsVarType::kInteger);
                colOf[std::size_t(li)][std::size_t(k)] = col;
                colMeta.emplace_back(li, k);
            }
            // At most one sweep direction per solid
            if (!s.options.empty()) {
                std::vector<HighsInt> idx;
                std::vector<double> val;
                idx.reserve(s.options.size());
                val.assign(s.options.size(), 1.0);
                for (int col : colOf[std::size_t(li)])
                    idx.push_back(static_cast<HighsInt>(col));
                highs.addRow(-kHighsInf, 1.0, static_cast<HighsInt>(idx.size()), idx.data(), val.data());
            }
        }

        // Deduplicated pairwise conflict rows: x_{a,p} + x_{b,q} <= 1
        std::set<std::pair<int, int>> seenConflicts;
        for (const auto& c : conflicts) {
            if (c.solidIdxA < 0 || c.solidIdxA >= n || c.solidIdxB < 0 || c.solidIdxB >= n)
                continue;
            const int lA = globalToLocal[std::size_t(c.solidIdxA)];
            const int lB = globalToLocal[std::size_t(c.solidIdxB)];
            if (lA < 0 || lB < 0 || lA == lB)
                continue;
            if (c.optIdxA < 0 || c.optIdxA >= int(colOf[std::size_t(lA)].size()) ||
                c.optIdxB < 0 || c.optIdxB >= int(colOf[std::size_t(lB)].size()))
                continue;
            int cA = colOf[std::size_t(lA)][std::size_t(c.optIdxA)];
            int cB = colOf[std::size_t(lB)][std::size_t(c.optIdxB)];
            if (cA > cB)
                std::swap(cA, cB);
            if (!seenConflicts.insert({cA, cB}).second)
                continue;
            const HighsInt idx[2] = {static_cast<HighsInt>(cA), static_cast<HighsInt>(cB)};
            const double val[2] = {1.0, 1.0};
            highs.addRow(-kHighsInf, 1.0, 2, idx, val);
        }

        // Multi-solid no-good cuts (e.g. from IntervalSolver infeasibility feedback)
        for (const auto& cut : multiNoGoodCuts) {
            bool allInComp = true;
            std::vector<HighsInt> cIdx;
            cIdx.reserve(cut.size());
            for (const auto& [g, k] : cut) {
                const int li = globalToLocal[std::size_t(g)];
                if (li < 0 || k < 0 || k >= int(colOf[std::size_t(li)].size())) {
                    allInComp = false;
                    break;
                }
                cIdx.push_back(static_cast<HighsInt>(colOf[std::size_t(li)][std::size_t(k)]));
            }
            if (!allInComp || cIdx.size() < 2)
                continue;
            std::vector<double> cVal(cIdx.size(), 1.0);
            highs.addRow(-kHighsInf, double(cIdx.size() - 1),
                         static_cast<HighsInt>(cIdx.size()), cIdx.data(), cVal.data());
        }

        // Alignment tie-breakers for moderate components (avoid variable bloat on huge graphs)
        if (compSize <= 64) {
            std::set<std::pair<int, int>> seenAlign;
            for (const auto& al : alignments) {
                if (al.dot < 0.90)
                    continue;
                if (al.solidIdxA < 0 || al.solidIdxA >= n || al.solidIdxB < 0 || al.solidIdxB >= n)
                    continue;
                const int lA = globalToLocal[std::size_t(al.solidIdxA)];
                const int lB = globalToLocal[std::size_t(al.solidIdxB)];
                if (lA < 0 || lB < 0 || lA == lB)
                    continue;
                if (al.optIdxA < 0 || al.optIdxA >= int(colOf[std::size_t(lA)].size()) ||
                    al.optIdxB < 0 || al.optIdxB >= int(colOf[std::size_t(lB)].size()))
                    continue;
                int cA = colOf[std::size_t(lA)][std::size_t(al.optIdxA)];
                int cB = colOf[std::size_t(lB)][std::size_t(al.optIdxB)];
                const int lo = std::min(cA, cB), hi = std::max(cA, cB);
                if (seenConflicts.count({lo, hi}) || !seenAlign.insert({lo, hi}).second)
                    continue;
                const double wA = (solids[std::size_t(al.solidIdxA)].volume > 0.0)
                    ? std::clamp(solids[std::size_t(al.solidIdxA)].volume / medianVol, 0.25, 40.0) : 1.0;
                const double wB = (solids[std::size_t(al.solidIdxB)].volume > 0.0)
                    ? std::clamp(solids[std::size_t(al.solidIdxB)].volume / medianVol, 0.25, 40.0) : 1.0;
                const double bonus = 0.02 * std::min(wA, wB) * al.dot;
                const int yCol = int(highs.getNumCol());
                highs.addCol(bonus, 0.0, 1.0, 0, nullptr, nullptr);
                const HighsInt idxA[2] = {static_cast<HighsInt>(yCol), static_cast<HighsInt>(cA)};
                const HighsInt idxB[2] = {static_cast<HighsInt>(yCol), static_cast<HighsInt>(cB)};
                const double valXY[2] = {1.0, -1.0};
                highs.addRow(-kHighsInf, 0.0, 2, idxA, valXY);
                highs.addRow(-kHighsInf, 0.0, 2, idxB, valXY);
            }
        }

        bool mipSolved = false;
        HighsModelStatus lastModelStatus = HighsModelStatus::kNotset;
        std::vector<int> chosenOptForComp(static_cast<std::size_t>(compSize), -1);

        // Solve + lazy directed sweep-dependency cycle cut loop
        for (int iter = 0; iter < 16; ++iter) {
            if (cancelled && cancelled()) {
                mipSolved = false;
                break;
            }
            const double usedSec = std::chrono::duration<double>(
                std::chrono::steady_clock::now() - startTime).count();
            const double remSec = totalBudget - usedSec;
            if (remSec <= 0.01) {
                mipSolved = false;
                break;
            }
            highs.setOptionValue("time_limit", std::max(0.02, std::min(timeLimitSec, remSec)));

            const HighsStatus st = highs.run();
            const HighsInfo& info = highs.getInfo();
            lastModelStatus = highs.getModelStatus();
            if ((st != HighsStatus::kOk && st != HighsStatus::kWarning) ||
                info.primal_solution_status != SolutionStatus::kSolutionStatusFeasible) {
                mipSolved = false;
                break;
            }
            const auto& colVals = highs.getSolution().col_value;
            std::vector<int> chosenCols(static_cast<std::size_t>(compSize), -1);
            std::vector<int> chosenSrc(static_cast<std::size_t>(compSize), 0);
            std::vector<int> chosenDst(static_cast<std::size_t>(compSize), 0);
            std::fill(chosenOptForComp.begin(), chosenOptForComp.end(), -1);
            for (int col = 0; col < int(colMeta.size()); ++col) {
                if (colVals[std::size_t(col)] > 0.5) {
                    const auto [li, okIdx] = colMeta[std::size_t(col)];
                    chosenOptForComp[std::size_t(li)] = okIdx;
                    chosenCols[std::size_t(li)] = col;
                    const auto& opt = solids[std::size_t(members[std::size_t(li)])].options[std::size_t(okIdx)];
                    chosenSrc[std::size_t(li)] = opt.sourceFace;
                    chosenDst[std::size_t(li)] = opt.targetFace;
                }
            }
            const auto cycles = detail::findAnyDirectedSweepCycle(chosenCols, chosenSrc, chosenDst);
            if (cycles.empty()) {
                mipSolved = true;
                break;
            }
            for (const auto& cyc : cycles) {
                std::vector<HighsInt> cIdx;
                std::vector<double> cVal(cyc.size(), 1.0);
                cIdx.reserve(cyc.size());
                for (int col : cyc)
                    cIdx.push_back(static_cast<HighsInt>(col));
                highs.addRow(-kHighsInf, double(cyc.size() - 1),
                             static_cast<HighsInt>(cIdx.size()), cIdx.data(), cVal.data());
                ++result.cycleCutsAdded;
            }
        }

        if (mipSolved) {
            result.usedHighs = true;
            if (lastModelStatus == HighsModelStatus::kOptimal)
                ++result.optimalComponents;
            else if (lastModelStatus == HighsModelStatus::kTimeLimit)
                ++result.timeLimitComponents;
            for (int li = 0; li < compSize; ++li) {
                if (chosenOptForComp[std::size_t(li)] >= 0) {
                    const int g = members[std::size_t(li)];
                    result.chosenOptionBySolidId[solids[std::size_t(g)].solidId] = chosenOptForComp[std::size_t(li)];
                }
            }
        } else {
            ++result.greedyFallbackComponents;
            detail::solveComponentGreedyFallback(
                solids, members, conflictPairLookup, alignAdj, bannedOptions, multiNoGoodCuts,
                result.chosenOptionBySolidId);
        }

        for (int g : members)
            globalToLocal[std::size_t(g)] = -1;
#else
        ++result.greedyFallbackComponents;
        detail::solveComponentGreedyFallback(
            solids, members, conflictPairLookup, alignAdj, bannedOptions, multiNoGoodCuts,
            result.chosenOptionBySolidId);
#endif
    }

    return result;
}

} // namespace SmeshSweepMipSolver

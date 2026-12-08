#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#ifdef CAE_HAS_HIGHS
#include <Highs.h>
#endif

namespace SmeshIntervalSolver
{

struct IntervalVariable
{
    int id = 0;
    double target = 1.0;
    int lowerBound = 1;
    int upperBound = 200;
    bool fixed = false;
};

struct IntervalSumConstraint
{
    int totalVarId = -1;
    std::vector<int> partVarIds;
};

enum class IntervalStatus
{
    Solved = 0,
    Infeasible,
    TimeLimit,
    Error
};

struct IntervalResult
{
    bool solved = false;
    bool usedHighs = false;
    IntervalStatus status = IntervalStatus::Error;
    bool optimal = false;
    std::vector<int> values;
};

inline IntervalResult solve(
    const std::vector<IntervalVariable>& vars,
    const std::vector<IntervalSumConstraint>& sumConstraints,
    double timeLimitSec = 0.20)
{
    IntervalResult out;
    const int n = int(vars.size());
    if (n <= 0) {
        out.solved = true;
        out.optimal = true;
        out.status = IntervalStatus::Solved;
        return out;
    }

    for (const auto& v : vars) {
        const int lb = std::max(1, v.lowerBound);
        if (v.lowerBound > v.upperBound || lb > v.upperBound) {
            out.status = IntervalStatus::Infeasible;
            return out;
        }
        if (v.fixed) {
            const long long rounded = std::llround(v.target);
            if (!std::isfinite(v.target) || rounded < lb || rounded > v.upperBound) {
                out.status = IntervalStatus::Infeasible;
                return out;
            }
        }
    }

#ifdef CAE_HAS_HIGHS
    Highs highs;
    highs.setOptionValue("output_flag", false);
    highs.setOptionValue("threads", 1);
    highs.setOptionValue("time_limit", std::max(0.02, timeLimitSec));
    highs.changeObjectiveSense(ObjSense::kMinimize);

    // For each interval variable g:
    //   n_g  (int, cost = 0)        in [lb, ub]
    //   d+_g (cont, cost = weight)  in [0, inf)
    //   d-_g (cont, cost = weight)  in [0, inf)
    //   row: n_g - d+_g + d-_g = target_g
    std::vector<int> intCols(std::size_t(n), -1);
    for (int i = 0; i < n; ++i) {
        const auto& v = vars[std::size_t(i)];
        const int lb = std::max(1, v.lowerBound);
        const int ub = std::max(lb, v.upperBound);
        const int clampedTarget = std::clamp(int(std::llround(v.target)), lb, ub);
        const double safeTarget = std::clamp(v.target, double(lb), double(ub));
        const double weight = 1.0 / std::max(1.0, safeTarget);

        const int nCol = int(highs.getNumCol());
        if (v.fixed) {
            highs.addCol(0.0, double(clampedTarget), double(clampedTarget), 0, nullptr, nullptr);
        } else {
            highs.addCol(0.0, double(lb), double(ub), 0, nullptr, nullptr);
        }
        highs.changeColIntegrality(nCol, HighsVarType::kInteger);
        intCols[std::size_t(i)] = nCol;

        const int dPlus = int(highs.getNumCol());
        highs.addCol(weight, 0.0, kHighsInf, 0, nullptr, nullptr);
        const int dMinus = int(highs.getNumCol());
        highs.addCol(weight, 0.0, kHighsInf, 0, nullptr, nullptr);

        const HighsInt rIdx[3] = {
            static_cast<HighsInt>(nCol),
            static_cast<HighsInt>(dPlus),
            static_cast<HighsInt>(dMinus)
        };
        const double rVal[3] = {1.0, -1.0, 1.0};
        highs.addRow(safeTarget, safeTarget, 3, rIdx, rVal);
    }

    for (const auto& sc : sumConstraints) {
        if (sc.totalVarId < 0 || sc.totalVarId >= n || sc.partVarIds.empty())
            continue;
        std::vector<HighsInt> idx;
        std::vector<double> val;
        idx.reserve(sc.partVarIds.size() + 1);
        val.reserve(sc.partVarIds.size() + 1);
        bool valid = true;
        for (int pid : sc.partVarIds) {
            if (pid < 0 || pid >= n || pid == sc.totalVarId) {
                valid = false;
                break;
            }
            idx.push_back(static_cast<HighsInt>(intCols[std::size_t(pid)]));
            val.push_back(1.0);
        }
        if (!valid)
            continue;
        idx.push_back(static_cast<HighsInt>(intCols[std::size_t(sc.totalVarId)]));
        val.push_back(-1.0);
        highs.addRow(0.0, 0.0, static_cast<HighsInt>(idx.size()), idx.data(), val.data());
    }

    const HighsStatus st = highs.run();
    const HighsInfo& info = highs.getInfo();
    const HighsModelStatus ms = highs.getModelStatus();
    out.usedHighs = true;
    if ((st != HighsStatus::kOk && st != HighsStatus::kWarning) ||
        info.primal_solution_status != SolutionStatus::kSolutionStatusFeasible) {
        if (ms == HighsModelStatus::kInfeasible || ms == HighsModelStatus::kUnboundedOrInfeasible)
            out.status = IntervalStatus::Infeasible;
        else if (ms == HighsModelStatus::kTimeLimit)
            out.status = IntervalStatus::TimeLimit;
        else
            out.status = IntervalStatus::Error;
        return out;
    }

    const auto& colVals = highs.getSolution().col_value;
    out.values.resize(std::size_t(n), 1);
    for (int i = 0; i < n; ++i) {
        const auto& v = vars[std::size_t(i)];
        const int lb = std::max(1, v.lowerBound);
        const int ub = std::max(lb, v.upperBound);
        const int val = std::clamp(int(std::llround(colVals[std::size_t(intCols[std::size_t(i)])])), lb, ub);
        if (v.fixed && val != std::clamp(int(std::llround(v.target)), lb, ub)) {
            IntervalResult fail;
            fail.usedHighs = true;
            fail.status = (ms == HighsModelStatus::kTimeLimit) ? IntervalStatus::TimeLimit : IntervalStatus::Error;
            return fail;
        }
        out.values[std::size_t(i)] = val;
    }
    for (const auto& sc : sumConstraints) {
        if (sc.totalVarId < 0 || sc.totalVarId >= n || sc.partVarIds.empty())
            continue;
        int sum = 0;
        for (int pid : sc.partVarIds) {
            if (pid >= 0 && pid < n)
                sum += out.values[std::size_t(pid)];
        }
        if (sum != out.values[std::size_t(sc.totalVarId)]) {
            IntervalResult fail;
            fail.usedHighs = true;
            fail.status = (ms == HighsModelStatus::kTimeLimit) ? IntervalStatus::TimeLimit : IntervalStatus::Error;
            return fail;
        }
    }
    out.solved = true;
    out.status = IntervalStatus::Solved;
    out.optimal = (ms == HighsModelStatus::kOptimal);
    return out;
#else
    (void)sumConstraints;
    (void)timeLimitSec;
    return out;
#endif
}

} // namespace SmeshIntervalSolver

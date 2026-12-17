#include "Pipeline/ProtectionPipeline.h"
#include <chrono>
#include <queue>

namespace EzProtector
{

void ProtectionPipeline::addPass(std::unique_ptr<IProtectionPass> pass)
{
    if (pass)
    {
        m_ownedPasses.push_back(std::move(pass));
    }
}

bool ProtectionPipeline::buildSchedule(std::string &errorOut)
{
    errorOut.clear();
    m_schedule.clear();

    const size_t n = m_ownedPasses.size();
    std::unordered_map<std::string_view, size_t> idToIndex;
    idToIndex.reserve(n);

    for (size_t i = 0; i < n; ++i)
    {
        const auto id = m_ownedPasses[i]->getId();
        if (!idToIndex.emplace(id, i).second)
        {
            errorOut = "Duplicate protection pass ID: " + std::string(id);
            return false;
        }
    }

    std::vector<std::vector<size_t>> adj(n);
    std::vector<size_t> indegree(n, 0);

    for (size_t i = 0; i < n; ++i)
    {
        for (const auto depId : m_ownedPasses[i]->getDependencies())
        {
            auto it = idToIndex.find(depId);
            if (it == idToIndex.end())
            {
                errorOut = "Pass '" + std::string(m_ownedPasses[i]->getId()) + "' depends on missing pass '" +
                           std::string(depId) + "'";
                return false;
            }
            adj[it->second].push_back(i);
            ++indegree[i];
        }
    }

    // Min-heap ordered by (ProtectionPhase, registration index) for deterministic phase-respecting Kahn's sort.
    auto cmp = [&](size_t a, size_t b) {
        const auto pa = static_cast<uint8_t>(m_ownedPasses[a]->getPhase());
        const auto pb = static_cast<uint8_t>(m_ownedPasses[b]->getPhase());
        if (pa != pb)
        {
            return pa > pb;
        }
        return a > b;
    };
    std::priority_queue<size_t, std::vector<size_t>, decltype(cmp)> ready(cmp);

    for (size_t i = 0; i < n; ++i)
    {
        if (indegree[i] == 0)
        {
            ready.push(i);
        }
    }

    while (!ready.empty())
    {
        const size_t u = ready.top();
        ready.pop();
        m_schedule.push_back(m_ownedPasses[u].get());

        for (size_t v : adj[u])
        {
            if (--indegree[v] == 0)
            {
                ready.push(v);
            }
        }
    }

    if (m_schedule.size() != n)
    {
        m_schedule.clear();
        errorOut = "Cycle detected in protection pass dependency graph";
        return false;
    }

    return true;
}

bool ProtectionPipeline::executeOnMir(MirBuilderContext &mir, ProtectionContext &ctx)
{
    for (IProtectionPass *pass : m_schedule)
    {
        const auto phase = pass->getPhase();
        if (phase != ProtectionPhase::PreSsaMir && phase != ProtectionPhase::PostSsaMir &&
            phase != ProtectionPhase::PreLoweringMir)
        {
            continue;
        }

        if (!pass->isEnabled(ctx.getPolicy()))
        {
            ctx.getTelemetry().recordPass({ std::string(pass->getId()),
                                            std::string(pass->getName()),
                                            phase,
                                            0.0,
                                            false,
                                            false,
                                            true,
                                            "disabled by policy" });
            continue;
        }

        const auto t0 = std::chrono::steady_clock::now();
        const ProtectionPassResult res = pass->runOnMir(mir, ctx);
        const auto t1 = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

        ctx.getTelemetry().recordPass({ std::string(pass->getId()),
                                        std::string(pass->getName()),
                                        phase,
                                        ms,
                                        res.executed,
                                        res.modified,
                                        res.succeeded,
                                        res.summary });

        if (!res.succeeded)
        {
            return false;
        }
    }
    return true;
}

bool ProtectionPipeline::executeOnSections(std::span<CodeSection *> sections, ProtectionContext &ctx)
{
    for (IProtectionPass *pass : m_schedule)
    {
        if (pass->getPhase() != ProtectionPhase::PostEmitSection)
        {
            continue;
        }

        if (!pass->isEnabled(ctx.getPolicy()))
        {
            ctx.getTelemetry().recordPass({ std::string(pass->getId()),
                                            std::string(pass->getName()),
                                            pass->getPhase(),
                                            0.0,
                                            false,
                                            false,
                                            true,
                                            "disabled by policy" });
            continue;
        }

        const auto t0 = std::chrono::steady_clock::now();
        const ProtectionPassResult res = pass->runOnSections(sections, ctx);
        const auto t1 = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

        ctx.getTelemetry().recordPass({ std::string(pass->getId()),
                                        std::string(pass->getName()),
                                        pass->getPhase(),
                                        ms,
                                        res.executed,
                                        res.modified,
                                        res.succeeded,
                                        res.summary });

        if (!res.succeeded)
        {
            return false;
        }
    }
    return true;
}

} // namespace EzProtector

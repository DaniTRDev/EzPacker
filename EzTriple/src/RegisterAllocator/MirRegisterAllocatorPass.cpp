#include "Builder/MirBuilderContext.h"
#include "Descriptors/TargetDesc.h"
#include "Diagnostics/DiagnosticCollector.h"
#include "Function/MirFunction.h"
#include "MirPasses/MirPassManager.h"
#include "MirPasses/Passes/CodeFlowAnalysisPass.h"
#include "MirPasses/Passes/LivenessAnalysisPass.h"
#include "RegisterAllocator/MirRegisterAllocator.h"
#include "RegisterAllocator/MirRegisterAllocatorPass.h"
#include "Printer/MirPrinter.h"
#include <array>
#include <cstddef>

/**
 * Caches the builder context, target allocator and result storage for this pass. Missing
 * target/context pointers are tolerated here and reported by run(), so construction never
 * dereferences them.
 */
MirRegisterAllocatorPass::MirRegisterAllocatorPass(MirBuilderContext *ctx,
                                                   TargetDesc *targetDesc,
                                                   bool coalescingEnabled,
                                                   RegAllocStrategyKind strategyKind) :
    m_ctx(ctx), m_regAllocator(targetDesc ? targetDesc->getRegisterAllocator() : nullptr),
    m_result(ctx ? ctx->getGlobalAllocator() : std::pmr::get_default_resource()), m_targetDesc(targetDesc),
    m_coalescingEnabled(coalescingEnabled), m_strategyKind(strategyKind)
{
}

/// Returns the diagnostic name of this pass.
const char *MirRegisterAllocatorPass::getName() const { return "RegisterAllocatorPass"; }

/// Runs once per function rather than once per module.
MirPassIterationPlace MirRegisterAllocatorPass::getIterationPlace() const { return MirPassIterationPlace::Function; }

/**
 * Builds and colors the interference graph for the function, iterating until no spills remain
 * or the iteration cap is reached, then rewrites virtual registers to physical ones.
 */
MirPassResult MirRegisterAllocatorPass::run(IntrusiveLinkedList<class MirFunction>::const_iterator it,
                                            class MirPassManager *passManager)
{
    MirFunction *func = *it;

    if (!m_ctx || !m_targetDesc || !m_regAllocator || !func || !passManager)
    {
        if (m_ctx)
        {
            m_ctx->getDiagCollector()->error(getName(),
                                             "Register allocator pass is missing its context, target descriptor, "
                                             "target allocator, or pass manager");
        }
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = false };
    }

    std::pmr::polymorphic_allocator<> alloc(m_ctx->getGlobalAllocator());
    RegisterAllocatorCtx *ctx =
            alloc.new_object<RegisterAllocatorCtx>(m_ctx, func, m_targetDesc, m_ctx->getGlobalAllocator());
    ctx->m_coalescingEnabled = m_coalescingEnabled;

    auto cleanupFailure = [&]() -> MirPassResult
    {
        if (passManager)
        {
            passManager->invalidateAnalysis();
        }
        alloc.delete_object(ctx);
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = false };
    };

    auto strategy = createRegisterAllocationStrategy(m_strategyKind);
    if (!strategy->allocate(func, m_ctx, m_targetDesc, m_regAllocator, passManager, ctx))
    {
        return cleanupFailure();
    }

    // Invalidate cached analyses once on completion so downstream passes see the rewritten MIR.
    passManager->invalidateAnalysis();

    m_result.m_contexts[func] = ctx;
    m_result.m_resolvedFunctions.insert(func);

    return { .m_modifiedMir = true, .m_executed = true, .m_succeeded = true };
}

/// Returns the per-function allocation results accumulated by run().
const MirRegisterAllocatorPassResult &MirRegisterAllocatorPass::getResult() const { return m_result; }

/**
 * Releases every per-function allocator context and clears the result sets.
 */
void MirRegisterAllocatorPass::reset()
{
    std::pmr::polymorphic_allocator<> alloc(m_ctx->getGlobalAllocator());
    for (auto &[func, ctx] : m_result.m_contexts)
    {
        alloc.delete_object(ctx);
    }

    m_result.m_contexts.clear();
    m_result.m_resolvedFunctions.clear();
}

/**
 * Emits a debug dump of each function that completed register allocation.
 */
void MirRegisterAllocatorPass::printResult()
{
    if (!m_ctx->getDiagCollector()->isDiagEnabledForType(Diag_Debug))
    {
        return;
    }

    auto log = m_ctx->getDiagCollector()->builder(Diag_Debug, "MirRegisterAllocatorPass");
    log << "Printing function register allocation result";

    for (auto &func : m_result.m_resolvedFunctions)
    {
        std::string str = MirPrinter::printToString(func, MirPrinterDetail::Detailed);
        log.appendNote(func->getSourceRef(), "{}", str);
    }
}

/// Declares the liveness analysis required before interference-graph construction.
std::vector<std::type_index> MirRegisterAllocatorPass::getDependencies() const
{
    return { std::type_index(typeid(LivenessAnalysisPass)) };
}
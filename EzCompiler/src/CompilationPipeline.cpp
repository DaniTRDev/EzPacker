#include "CompilationPipeline.h"
#include "DriverContext.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include "Block/MirBlock.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Instruction/MirTargetInstructionDesc.h"
#include "MirPasses/MirPass.h"
#include "MirPasses/Passes/CodeFlowAnalysisPass.h"
#include "MirPasses/Passes/MirAliasAnalysisPass.h"
#include "MirPasses/Passes/MirCfgSimplifyPass.h"
#include "MirPasses/Passes/MirGvnPass.h"
#include "MirPasses/Passes/MirInlinerPass.h"
#include "MirPasses/Passes/MirLicmPass.h"
#include "MirPasses/Passes/MirIndVarStrengthReducePass.h"
#include "MirPasses/Passes/MirLoopRotatePass.h"
#include "MirPasses/Passes/MirMem2RegPass.h"
#include "MirPasses/Passes/NonSsaToSsaPass.h"
#include "MirPasses/Passes/LivenessAnalysisPass.h"
#include "MirPasses/Passes/MirPeepholePass.h"
#include "MirPasses/Passes/MirVerifierPass.h"
#include "Legalizer/MirFunctionSignatureLegalizerPass.h"
#include "Legalizer/MirLegalizerPass.h"
#include "AbiLowerer/MirAbiLowererPass.h"
#include "InstructionSelector/MirInstructionSelectorPass.h"
#include "RegisterAllocator/MirRegisterAllocatorPass.h"
#include "FrameLowerer/MirFrameLowererPass.h"
#include "Passes/MirBlockLayoutPass.h"
#include "Passes/MirTargetPeepholePass.h"
#include "MirPasses/MirPassManager.h"
#include "Printer/MirPrinter.h"
#include "Concurrency/ThreadPool.h"
#include "Concurrency/ParallelFor.h"
#include "InstructionSelector/MirInstructionSelector.h"
#include "InstructionSelector/MirAddressingModeMatcher.h"
#include "Legalizer/MirLegalizer.h"
#include "FrameLowerer/MirFrameLowerer.h"
#include "RegisterAllocator/MirRegisterAllocator.h"
#include "Core/ProtectionContext.h"
#include "Core/ProtectionPolicy.h"
#include "Pipeline/ProtectionPassRegistry.h"
#include "Pipeline/ProtectionPipeline.h"
#include "Target/TargetPlatformSpec.h"
#include <atomic>
#include <chrono>
#include <thread>

namespace EzCompiler
{

namespace
{

/**
 * Walks every function/block/instruction once, delegating the textual representation to a
 * formatter. Shared by dumpCurrentMir() and dumpAssembly(), which previously duplicated the walk.
 */
template <typename Formatter>
std::string dumpFunctions(MirBuilderContext *bCtx, Formatter &formatter)
{
    std::string out;
    if (!bCtx)
    {
        return out;
    }

    for (const MirFunction *func : bCtx->getFunctions())
    {
        if (!func)
        {
            continue;
        }

        formatter.beginFunction(out, func);

        for (const MirBlock *block : func->getBlocks())
        {
            formatter.beginBlock(out, func, block);

            for (const MirInstruction *inst : block->getInstructions())
            {
                formatter.instruction(out, inst);
            }
        }

        formatter.endFunction(out, func);
    }

    return out;
}

/// Formats the generic MIR dump (function/block/instruction with indentation).
struct MirDumpFormatter
{
    void beginFunction(std::string &out, const MirFunction *func) const
    {
        if (func && func->isDeclaration())
        {
            out += std::format("declare @{}();\n\n", func->getName());
            return;
        }
        out += std::format("function @{}() {{\n", func->getName());
    }

    void beginBlock(std::string &out, const MirFunction *, const MirBlock *block) const
    {
        out += std::format("{}:\n", block->getName());
    }

    void instruction(std::string &out, const MirInstruction *inst) const { out += std::format("    {}\n", inst->toString()); }

    void endFunction(std::string &out, const MirFunction *func) const
    {
        if (func && func->isDeclaration())
        {
            return;
        }
        out += "}\n\n";
    }
};

/// Formats the assembly-like listing (global labels, per-block labels, mnemonics).
struct AssemblyDumpFormatter
{
    void beginFunction(std::string &out, const MirFunction *func) const
    {
        if (func && func->isDeclaration())
        {
            out += std::format(".extern {}\n\n", func->getName());
            return;
        }
        out += std::format(".globl {}\n", func->getName());
        out += std::format("{}:\n", func->getName());
    }

    void beginBlock(std::string &out, const MirFunction *func, const MirBlock *block) const
    {
        out += std::format(".{}_{}:\n", func->getName(), block->getName());
    }

    void instruction(std::string &out, const MirInstruction *inst) const
    {
        if (inst->getTargetDesc())
        {
            out += std::format("    {}\n", inst->getTargetDesc()->getName());
        }
        else
        {
            out += std::format("    {}\n", inst->getOpCodeName());
        }
    }

    void endFunction(std::string &, const MirFunction *) const {}
};

struct WorkerBackendInstances
{
    std::unique_ptr<MirInstructionSelector> isel;
    std::unique_ptr<MirAddressingModeMatcher> matcher;
    std::unique_ptr<MirLegalizer> legalizer;
    std::unique_ptr<MirFrameLowerer> frameLowerer;
    std::unique_ptr<MirRegisterAllocator> regAlloc;
};

thread_local WorkerBackendInstances *t_workerBackends = nullptr;
thread_local FunctionTelemetryBuffer *t_telemetryBuffer = nullptr;

class WorkerBackendGuard
{
  public:
    WorkerBackendGuard(WorkerBackendInstances *backends, FunctionTelemetryBuffer *telemetryBuf) noexcept :
        m_prevBackends(t_workerBackends), m_prevTelemetry(t_telemetryBuffer)
    {
        t_workerBackends = backends;
        t_telemetryBuffer = telemetryBuf;
    }
    ~WorkerBackendGuard() noexcept
    {
        t_workerBackends = m_prevBackends;
        t_telemetryBuffer = m_prevTelemetry;
    }

    WorkerBackendGuard(const WorkerBackendGuard &) = delete;
    WorkerBackendGuard &operator=(const WorkerBackendGuard &) = delete;

  private:
    WorkerBackendInstances *m_prevBackends;
    FunctionTelemetryBuffer *m_prevTelemetry;
};

} // namespace

CompilationPipeline::CompilationPipeline(DriverContext &ctx) : m_ctx(ctx)
{
    if (!m_ctx.getOptions().pipelineDumpJsonPath.empty())
    {
        m_telemetry = std::make_unique<PipelineTelemetry>();
        m_ctx.setPipelineTelemetry(m_telemetry.get());
        m_telemetry->setTarget(m_ctx.getOptions().target.toString());
        m_telemetry->setInputFile(m_ctx.getOptions().inputFilePath);

        std::string optStr = "O0";
        switch (m_ctx.getOptions().optLevel)
        {
        case OptimizationLevel::O0: optStr = "O0"; break;
        case OptimizationLevel::O1: optStr = "O1"; break;
        case OptimizationLevel::O2: optStr = "O2"; break;
        case OptimizationLevel::Os: optStr = "Os"; break;
        }
        m_telemetry->setOptLevel(optStr);
        m_telemetry->bindSourceManager(m_ctx.getSourceManager());

        if (m_ctx.getDiagCollector())
        {
            m_ctx.getDiagCollector()->addListener(m_telemetry.get());
        }
    }
}

void CompilationPipeline::writeTelemetryIfRequested()
{
    if (m_ctx.getOptions().instStats)
    {
        if (MirBuilderContext *bCtx = m_ctx.getBuilderContext())
        {
            std::unordered_map<std::string_view, size_t> counts;
            size_t total = 0;
            for (const MirFunction *func : bCtx->getFunctions())
            {
                if (!func || func->isDeclaration())
                    continue;
                for (const MirBlock *block : func->getBlocks())
                {
                    if (!block)
                        continue;
                    for (const MirInstruction *inst : block->getInstructions())
                    {
                        if (!inst || inst->isErased())
                            continue;
                        ++total;
                        const MirTargetInstructionDesc *desc = inst->getTargetDesc();
                        std::string_view kind = "ALU/Other";
                        if (desc)
                        {
                            const MirInstructionFlags flags = desc->getTargetFlags();
                            if (flags & MirInstructionFlags::IsCall)
                                kind = "Call";
                            else if (flags & MirInstructionFlags::IsReturn)
                                kind = "Return";
                            else if ((flags & MirInstructionFlags::IsBranch) || (flags & MirInstructionFlags::IsTerminator))
                                kind = "Branch";
                            else if ((flags & MirInstructionFlags::ReadsMemory) && (flags & MirInstructionFlags::WritesMemory))
                                kind = "LoadStore";
                            else if (flags & MirInstructionFlags::ReadsMemory)
                                kind = "Load";
                            else if (flags & MirInstructionFlags::WritesMemory)
                                kind = "Store";
                            else if ((flags & MirInstructionFlags::IsMove) || (flags & MirInstructionFlags::IsPureImmediate))
                                kind = "Move";
                            else if (flags & MirInstructionFlags::SetsUnorderedFloatFlags)
                                kind = "Compare";
                        }
                        ++counts[kind];
                    }
                }
            }
            std::vector<std::pair<std::string_view, size_t>> sorted(counts.begin(), counts.end());
            std::sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) {
                if (a.second != b.second)
                    return a.second > b.second;
                return a.first < b.first;
            });
            std::lock_guard<std::mutex> lock(m_ioMutex);
            std::cout << "[InstStats] Total: " << total << "\n";
            for (const auto &[kind, count] : sorted)
            {
                std::cout << "[InstStats] " << kind << ": " << count << "\n";
            }
        }
    }
    if (m_telemetry && !m_ctx.getOptions().pipelineDumpJsonPath.empty())
    {
        m_telemetry->setAssembly(dumpAssembly());
        m_telemetry->writeToFile(m_ctx.getOptions().pipelineDumpJsonPath);
    }
}

bool CompilationPipeline::runPipeline()
{
    MirBuilderContext *bCtx = m_ctx.getBuilderContext();
    if (!bCtx)
    {
        writeTelemetryIfRequested();
        return false;
    }

    if (m_telemetry)
    {
        m_telemetry->setInitialMir(dumpCurrentMir());
    }

    if (m_ctx.getOptions().optLevel == OptimizationLevel::O2 ||
        m_ctx.getOptions().optLevel == OptimizationLevel::O1)
    {
        MirInlinerConfig inlCfg;
        if (m_ctx.getOptions().optLevel == OptimizationLevel::O1)
        {
            inlCfg.m_maxCalleeInsts = 25;
            inlCfg.m_singleCallInternalMaxInsts = 100;
        }
        else if (m_ctx.getOptions().optLevel == OptimizationLevel::O2)
        {
            inlCfg.m_maxCalleeInsts = 45;
            inlCfg.m_singleCallInternalMaxInsts = 180;
            inlCfg.m_maxCallerInsts = 800;
        }
        MirInlinerPass inliner(bCtx, inlCfg);
        const auto inlStart = std::chrono::steady_clock::now();
        inliner.runOnModule(bCtx, nullptr);
        if (m_ctx.getOptions().timePasses)
        {
            const double inlMs =
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - inlStart).count();
            std::lock_guard<std::mutex> lock(m_ioMutex);
            std::cout << "[Time] MirInlinerPass: " << inlMs << " ms (inlined " << inliner.getInlinedCount()
                      << ")\n";
        }
    }

    std::vector<MirFunction *> worklist;
    for (MirFunction *func : bCtx->getFunctions())
    {
        if (func && !func->isDeclaration())
        {
            worklist.push_back(func);
        }
    }

    size_t effectiveJobs = m_ctx.getOptions().jobs;
    if (effectiveJobs == 0)
    {
        effectiveJobs = static_cast<size_t>(std::thread::hardware_concurrency());
        if (effectiveJobs == 0)
        {
            effectiveJobs = 1;
        }
    }

    auto processFunction = [&](MirFunction *func,
                               MirPassManager &middleEndManager,
                               MirPassManager &legalizationManager,
                               MirPassManager &targetLoweringManager) -> bool
    {
        middleEndManager.setActiveFunction(func);
        legalizationManager.setActiveFunction(func);
        targetLoweringManager.setActiveFunction(func);

        // 0. Input MIR Verification Pass (verifies SizeMatch, operand types, invariants before middle-end)
        if (!runInputVerification(func, middleEndManager))
        {
            return false;
        }

        // 1. Middle-End Passes (CFG, SSA, Liveness)
        if (!runMiddleEndPasses(func, middleEndManager))
        {
            return false;
        }

        if (m_ctx.getOptions().emissionStage == EmissionStage::GenericMir)
        {
            return true;
        }

        // 2. Legalization Passes (Signatures, Ops, Types)
        if (!runLegalizationPasses(func, legalizationManager))
        {
            return false;
        }

        if (m_ctx.getOptions().emissionStage == EmissionStage::LegalizedMir)
        {
            return true;
        }

        // 3. Backend Target Lowering (ABI, ISel, RegAlloc, Frame)
        if (!runTargetLoweringPasses(func, targetLoweringManager))
        {
            return false;
        }

        return true;
    };

    // Serial fast-path when jobs <= 1 or fewer than 2 defined functions, or when EzProtector is active
    // (EzProtector requires a module-level barrier between middle-end SSA and legalization).
    const auto &ezprotOpts = m_ctx.getOptions();
    const bool ezprotActive = ezprotOpts.ezprotDebug || !ezprotOpts.ezprotProfile.empty();
    if (ezprotActive)
    {
        MirPassManager middleEndManager(m_ctx.getDiagCollector(), m_ctx.getSessionAllocator());
        middleEndManager.setTestMode();
        middleEndManager.addPass<CodeFlowAnalysisPass>(bCtx);
        middleEndManager.addPass<MirAliasAnalysisPass>(bCtx);

        for (MirFunction *func : worklist)
        {
            MirWorkerScope workerScope(func, nullptr);
            middleEndManager.setActiveFunction(func);
            if (!runInputVerification(func, middleEndManager) || !runMiddleEndPasses(func, middleEndManager))
            {
                writeTelemetryIfRequested();
                return false;
            }
        }

        if (ezprotOpts.emissionStage == EmissionStage::GenericMir)
        {
            writeTelemetryIfRequested();
            return true;
        }

        const auto level = EzProtector::ProtectionPolicy::parseLevel(
                ezprotOpts.ezprotProfile.empty() ? "balanced" : ezprotOpts.ezprotProfile);
        EzProtector::ProtectionPolicy policy =
                EzProtector::ProtectionPolicy::fromPreset(level.value_or(EzProtector::ProtectionLevel::Balanced));
        policy.enableDebugInfo = ezprotOpts.ezprotDebug;
        EzProtector::ProtectionContext pCtx(
                EzProtector::TargetPlatformSpec::fromTriple(ezprotOpts.target.toString()),
                policy,
                m_ctx.getDiagCollector(),
                std::pmr::get_default_resource());
        EzProtector::ProtectionPassRegistry reg;
        reg.registerBuiltinPasses();
        EzProtector::ProtectionPipeline protPipeline;
        for (auto &p : reg.createAllPasses())
        {
            protPipeline.addPass(std::move(p));
        }
        std::string schedErr;
        if (!protPipeline.buildSchedule(schedErr) || !protPipeline.executeOnMir(*bCtx, pCtx))
        {
            std::lock_guard<std::mutex> lock(m_ioMutex);
            std::cerr << (schedErr.empty() ? "EzProtector pipeline failed" : schedErr) << '\n';
            writeTelemetryIfRequested();
            return false;
        }
        if (ezprotOpts.ezprotDebug)
        {
            MirPassManager verifyMgr(m_ctx.getDiagCollector(), std::pmr::get_default_resource());
            MirVerifierPass postProtVerifier(bCtx);
            for (MirFunction *f : bCtx->getFunctions())
            {
                if (f && !f->isDeclaration() && !verifyMgr.runOnFunction(&postProtVerifier, f, bCtx).m_succeeded)
                {
                    std::lock_guard<std::mutex> lock(m_ioMutex);
                    std::cerr << "MirVerifierPass failed after EzProtector (--ezprot_debug)\n";
                    writeTelemetryIfRequested();
                    return false;
                }
            }
            std::lock_guard<std::mutex> lock(m_ioMutex);
            std::cerr << pCtx.getDebugInfo().formatReport();
        }

        MirPassManager legalizationManager(m_ctx.getDiagCollector(), m_ctx.getSessionAllocator());
        legalizationManager.setTestMode();

        MirPassManager targetLoweringManager(m_ctx.getDiagCollector(), m_ctx.getSessionAllocator());
        targetLoweringManager.setTestMode();
        targetLoweringManager.addPass<CodeFlowAnalysisPass>(bCtx);
        targetLoweringManager.addPass<LivenessAnalysisPass>(bCtx);

        for (MirFunction *func : worklist)
        {
            MirWorkerScope workerScope(func, nullptr);
            legalizationManager.setActiveFunction(func);
            targetLoweringManager.setActiveFunction(func);
            if (!runLegalizationPasses(func, legalizationManager))
            {
                writeTelemetryIfRequested();
                return false;
            }
            if (ezprotOpts.emissionStage == EmissionStage::LegalizedMir)
            {
                continue;
            }
            if (!runTargetLoweringPasses(func, targetLoweringManager))
            {
                writeTelemetryIfRequested();
                return false;
            }
        }

        writeTelemetryIfRequested();
        return true;
    }

    if (effectiveJobs <= 1 || worklist.size() < 2)
    {
        MirPassManager middleEndManager(m_ctx.getDiagCollector(), m_ctx.getSessionAllocator());
        middleEndManager.setTestMode();
        middleEndManager.addPass<CodeFlowAnalysisPass>(bCtx);
        middleEndManager.addPass<MirAliasAnalysisPass>(bCtx);

        MirPassManager legalizationManager(m_ctx.getDiagCollector(), m_ctx.getSessionAllocator());
        legalizationManager.setTestMode();

        MirPassManager targetLoweringManager(m_ctx.getDiagCollector(), m_ctx.getSessionAllocator());
        targetLoweringManager.setTestMode();
        targetLoweringManager.addPass<CodeFlowAnalysisPass>(bCtx);
        targetLoweringManager.addPass<LivenessAnalysisPass>(bCtx);

        for (MirFunction *func : worklist)
        {
            MirWorkerScope workerScope(func, nullptr);
            if (!processFunction(func, middleEndManager, legalizationManager, targetLoweringManager))
            {
                writeTelemetryIfRequested();
                return false;
            }
        }

        writeTelemetryIfRequested();
        return true;
    }

    // Parallel per-function execution path.
    // Compute per-function instruction counts for accurate LPT scheduling and worker clamping
    // (avoids spawning excessive threads on tiny translation units).
    std::vector<size_t> funcInstCounts(worklist.size(), 0);
    size_t totalInsts = 0;
    for (size_t i = 0; i < worklist.size(); ++i)
    {
        size_t count = 0;
        for (const MirBlock *b : worklist[i]->getBlocks())
        {
            if (b)
                count += b->getInstructions().size();
        }
        funcInstCounts[i] = count;
        totalInsts += count;
    }

    const size_t maxUsefulWorkers = std::max<size_t>(1, totalInsts / 500);
    const size_t numWorkers = std::min({ effectiveJobs, worklist.size(), maxUsefulWorkers });
    m_ctx.ensureWorkerArenas(numWorkers);

    std::vector<std::pmr::vector<DiagnosticMessage>> diagBuffers;
    diagBuffers.reserve(worklist.size());
    std::pmr::memory_resource *diagAlloc = m_ctx.getDiagCollector()->getAllocator();
    for (size_t i = 0; i < worklist.size(); ++i)
    {
        diagBuffers.emplace_back(diagAlloc);
    }

    std::vector<FunctionTelemetryBuffer> telemetryBuffers(m_telemetry ? worklist.size() : 0);

    TargetDesc *targetDesc = m_ctx.getTargetDesc();
    DiagnosticCollector *diagCollector = m_ctx.getDiagCollector();
    EzCore::Concurrency::ThreadPool pool(numWorkers);

    // Longest-Processing-Time-First (LPT) scheduling: dispatch largest functions (by instruction count)
    // first to minimize parallel makespan tail latency while preserving deterministic 0..M-1
    // diagnostic and telemetry merge order.
    std::vector<size_t> dispatchOrder(worklist.size());
    for (size_t i = 0; i < worklist.size(); ++i)
    {
        dispatchOrder[i] = i;
    }
    std::stable_sort(dispatchOrder.begin(),
                     dispatchOrder.end(),
                     [&funcInstCounts](size_t a, size_t b)
                     { return funcInstCounts[a] > funcInstCounts[b]; });

    std::atomic<size_t> nextFuncIdx{ 0 };
    std::atomic<bool> anyFailed{ false };

    EzCore::Concurrency::parallelFor(&pool, 0, numWorkers, [&](size_t workerIdx)
    {
        std::pmr::monotonic_buffer_resource *workerArena = m_ctx.getWorkerArena(workerIdx);
        MirBuilderContext::setWorkerArena(workerArena);

        MirPassManager middleEndManager(diagCollector, workerArena);
        middleEndManager.setTestMode();
        middleEndManager.addPass<CodeFlowAnalysisPass>(bCtx);
        middleEndManager.addPass<MirAliasAnalysisPass>(bCtx);

        MirPassManager legalizationManager(diagCollector, workerArena);
        legalizationManager.setTestMode();

        MirPassManager targetLoweringManager(diagCollector, workerArena);
        targetLoweringManager.setTestMode();
        targetLoweringManager.addPass<CodeFlowAnalysisPass>(bCtx);
        targetLoweringManager.addPass<LivenessAnalysisPass>(bCtx);

        WorkerBackendInstances backends;
        if (targetDesc)
        {
            backends.isel = targetDesc->createInstructionSelector();
            backends.matcher = targetDesc->createAddressingModeMatcher();
            backends.legalizer = targetDesc->createLegalizer();
            backends.frameLowerer = targetDesc->createFrameLowerer();
            backends.regAlloc = targetDesc->createRegisterAllocator();
        }

        while (!anyFailed.load(std::memory_order_acquire))
        {
            const size_t orderPos = nextFuncIdx.fetch_add(1, std::memory_order_relaxed);
            if (orderPos >= dispatchOrder.size())
            {
                break;
            }
            const size_t i = dispatchOrder[orderPos];

            MirFunction *func = worklist[i];
            MirWorkerScope workerScope(func, workerArena);
            DiagnosticThreadBufferGuard diagGuard(&diagBuffers[i]);
            FunctionTelemetryBuffer *tBuf = m_telemetry ? &telemetryBuffers[i] : nullptr;
            WorkerBackendGuard backendGuard(&backends, tBuf);

            if (!processFunction(func, middleEndManager, legalizationManager, targetLoweringManager))
            {
                anyFailed.store(true, std::memory_order_release);
                break;
            }
        }

        MirBuilderContext::setWorkerArena(nullptr);
    });

    // Deterministically flush buffered diagnostics and telemetry in 0..M-1 function order.
    for (size_t i = 0; i < worklist.size(); ++i)
    {
        diagCollector->flushBufferedMessages(diagBuffers[i]);
        if (m_telemetry)
        {
            m_telemetry->mergeBuffer(std::move(telemetryBuffers[i]));
        }
    }

    if (anyFailed.load(std::memory_order_acquire))
    {
        writeTelemetryIfRequested();
        return false;
    }

    writeTelemetryIfRequested();
    return true;
}

void CompilationPipeline::printPassRunning(std::string_view passName, const MirFunction *func) const
{
    if (m_ctx.getOptions().printPasses)
    {
        std::lock_guard<std::mutex> lock(m_ioMutex);
        std::cout << "[Pass] Running " << passName << " on " << (func ? func->getName() : "") << std::endl;
    }
}

bool CompilationPipeline::reportPassFailure(const char *message)
{
    m_ctx.getDiagCollector()->error("EzCompiler", "{}", message);
    return false;
}

void CompilationPipeline::recordPassTelemetry(std::string_view passName,
                                              std::string_view stage,
                                              MirFunction *func,
                                              MirPassManager *passManager,
                                              const ::MirPassResult &result,
                                              double durationMs,
                                              CodeFlowAnalysisPass *cfPass,
                                              LivenessAnalysisPass *lvPass)
{
    if (!m_telemetry)
    {
        return;
    }

    PassTelemetryRecord rec;
    rec.index = t_telemetryBuffer ? 0 : m_passCounter++;
    rec.passName = std::string(passName);
    rec.stage = std::string(stage);
    rec.functionName = func ? std::string(func->getName()) : "";
    rec.passType = result.m_modifiedMir ? "Transform" : "Analysis";
    rec.durationMs = durationMs;
    rec.modifiedMir = result.m_modifiedMir;
    rec.blockCount = func ? func->getBlockCount() : 0;

    size_t instCount = 0;
    if (func)
    {
        for (const MirBlock *b : func->getBlocks())
        {
            instCount += b->getInstructions().size();
        }
    }
    rec.instructionCount = instCount;
    rec.mirDump = func ? MirPrinter::printToString(func, MirPrinterDetail::General) : dumpCurrentMir();

    if (t_telemetryBuffer)
    {
        t_telemetryBuffer->passes.push_back(std::move(rec));
    }
    else
    {
        m_telemetry->recordPass(std::move(rec));
    }

    if (func)
    {
        captureFunctionTelemetry(func, passManager, cfPass, lvPass);
    }
}

void CompilationPipeline::captureFunctionTelemetry(MirFunction *func,
                                                       MirPassManager *passManager,
                                                       CodeFlowAnalysisPass *cfPass,
                                                       LivenessAnalysisPass *lvPass)
{
    if (!func || !m_telemetry)
    {
        return;
    }

    FunctionTelemetry ft;
    ft.name = std::string(func->getName());

    if (!cfPass && passManager)
    {
        cfPass = passManager->getCachedAnalysis<CodeFlowAnalysisPass>();
    }
    if (!lvPass && passManager)
    {
        lvPass = passManager->getCachedAnalysis<LivenessAnalysisPass>();
    }

    for (const MirBlock *block : func->getBlocks())
    {
        CfgBlockTelemetry blk;
        blk.id = block->getId();
        blk.name = std::string(block->getName());
        blk.instructionCount = block->getInstructions().size();

        for (const MirInstruction *inst : block->getInstructions())
        {
            blk.instructions.push_back(inst->toString());
        }

        if (cfPass && cfPass->getResult())
        {
            const CodeFlowResult *cfg = cfPass->getResult();
            for (MirId predId : cfg->getPredecessors(block->getId()))
            {
                MirBlock *predBlk = func->getBlock(predId);
                if (predBlk)
                {
                    blk.predecessors.push_back(std::string(predBlk->getName()));
                }
                else
                {
                    blk.predecessors.push_back(std::format("%blk{}", predId));
                }
            }
            for (MirId succId : cfg->getSuccessors(block->getId()))
            {
                MirBlock *succBlk = func->getBlock(succId);
                if (succBlk)
                {
                    blk.successors.push_back(std::string(succBlk->getName()));
                }
                else
                {
                    blk.successors.push_back(std::format("%blk{}", succId));
                }
            }
        }

        ft.blocks.push_back(std::move(blk));

        if (lvPass && lvPass->getResult())
        {
            LivenessResult *lres = lvPass->getResult();
            LivenessBlockTelemetry lbt;
            lbt.blockId = block->getId();
            lbt.blockName = std::string(block->getName());

            lres->forEachDef(block->getId(),
                             [&](const MirRegisterRef &ref) { lbt.def.push_back(MirPrinter::printToString(ref)); });
            lres->forEachUse(block->getId(),
                             [&](const MirRegisterRef &ref) { lbt.use.push_back(MirPrinter::printToString(ref)); });
            lres->forEachLiveIn(
                    block->getId(),
                    [&](const MirRegisterRef &ref) { lbt.liveIn.push_back(MirPrinter::printToString(ref)); });
            lres->forEachLiveOut(
                    block->getId(),
                    [&](const MirRegisterRef &ref) { lbt.liveOut.push_back(MirPrinter::printToString(ref)); });

            ft.liveness.push_back(std::move(lbt));
        }
    }

    if (func->getAnalysisData())
    {
        ft.frameLayout.isComputed = true;
        ft.frameLayout.calleeSaveSize = func->getAnalysisData()->m_calleeSavedAreaSize;
        ft.frameLayout.totalSize = func->getAnalysisData()->m_totalFrameSize;
        ft.frameLayout.hasCalls = func->getAnalysisData()->m_hasCalls;
        ft.frameLayout.hasDynamicAllocs = func->getAnalysisData()->m_hasDynamicAllocs;
        for (const auto &regRef : func->getUsedCalleeSavedRegs())
        {
            ft.frameLayout.usedCalleeSavedRegs.push_back(MirPrinter::printToString(regRef));
        }
    }

    if (t_telemetryBuffer)
    {
        t_telemetryBuffer->functionAnalyses.emplace_back(std::string(func->getName()), std::move(ft));
    }
    else
    {
        m_telemetry->updateFunctionAnalysis(std::string(func->getName()), std::move(ft));
    }
}

template <typename PassT, typename... Args>
bool CompilationPipeline::runCheckedPass(std::string_view passName,
                                         std::string_view stage,
                                         MirFunction *func,
                                         MirPassManager *passManager,
                                         const char *failureMessage,
                                         Args &&...args)
{
    return runCheckedPassWithResult<PassT>(
            passName, stage, func, passManager, failureMessage, nullptr, std::forward<Args>(args)...);
}

template <typename PassT, typename... Args>
bool CompilationPipeline::runCheckedPassWithResult(std::string_view passName,
                                                   std::string_view stage,
                                                   MirFunction *func,
                                                   MirPassManager *passManager,
                                                   const char *failureMessage,
                                                   bool *outModified,
                                                   Args &&...args)
{
    printPassRunning(passName, func);

    const auto start = std::chrono::steady_clock::now();
    PassT pass(std::forward<Args>(args)...);
    if constexpr (std::is_same_v<PassT, MirLegalizerPass>)
    {
        if (t_workerBackends && t_workerBackends->legalizer)
            pass.setLegalizer(t_workerBackends->legalizer.get());
    }
    else if constexpr (std::is_same_v<PassT, MirInstructionSelectorPass>)
    {
        if (t_workerBackends && t_workerBackends->isel)
            pass.setInstructionSelector(t_workerBackends->isel.get());
        if (t_workerBackends && t_workerBackends->matcher)
            pass.setAddressingModeMatcher(t_workerBackends->matcher.get());
    }
    else if constexpr (std::is_same_v<PassT, MirRegisterAllocatorPass>)
    {
        if (t_workerBackends && t_workerBackends->regAlloc)
            pass.setRegisterAllocator(t_workerBackends->regAlloc.get());
    }
    else if constexpr (std::is_same_v<PassT, MirFrameLowererPass>)
    {
        if (t_workerBackends && t_workerBackends->frameLowerer)
            pass.setFrameLowerer(t_workerBackends->frameLowerer.get());
    }
    ::MirPassResult result = pass.run(m_ctx.getBuilderContext()->getFunctions().to_iterator(func), passManager);
    if (outModified)
    {
        *outModified = result.m_modifiedMir;
    }
    const double elapsedMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    if (m_ctx.getOptions().timePasses)
    {
        std::lock_guard<std::mutex> lock(m_ioMutex);
        std::cout << "[Time] " << passName << ": " << elapsedMs << " ms\n";
    }

    CodeFlowAnalysisPass *cfPass = nullptr;
    LivenessAnalysisPass *lvPass = nullptr;
    if constexpr (std::is_same_v<PassT, CodeFlowAnalysisPass>)
    {
        cfPass = &pass;
    }
    if constexpr (std::is_same_v<PassT, LivenessAnalysisPass>)
    {
        lvPass = &pass;
    }

    if (m_telemetry)
    {
        recordPassTelemetry(passName, stage, func, passManager, result, elapsedMs, cfPass, lvPass);
    }

    if (!result.m_succeeded)
    {
        return reportPassFailure(failureMessage);
    }
    return true;
}

bool CompilationPipeline::runInputVerification(MirFunction *func, MirPassManager &passManager)
{
    MirBuilderContext *bCtx = m_ctx.getBuilderContext();
    return runCheckedPass<MirVerifierPass>(
            "MirVerifierPass", "Verification", func, &passManager, "Input MIR verification failed", bCtx);
}

bool CompilationPipeline::runMiddleEndPasses(MirFunction *func, MirPassManager &passManager)
{
    MirBuilderContext *bCtx = m_ctx.getBuilderContext();
    passManager.invalidateAnalysis();

    // Materialize the CFG analysis so subsequent passes can retrieve it from the manager.
    printPassRunning("CodeFlowAnalysisPass", func);
    const auto cfStart = std::chrono::steady_clock::now();
    CodeFlowAnalysisPass *cfPass = passManager.getAnalysis<CodeFlowAnalysisPass>(bCtx);
    (void)cfPass;
    const double cfElapsedMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - cfStart).count();
    if (m_ctx.getOptions().timePasses)
    {
        std::lock_guard<std::mutex> lock(m_ioMutex);
        std::cout << "[Time] CodeFlowAnalysisPass: " << cfElapsedMs << " ms\n";
    }
    if (m_telemetry)
    {
        ::MirPassResult cfRes{ false, true, true };
        recordPassTelemetry("CodeFlowAnalysisPass", "MiddleEnd", func, &passManager, cfRes, cfElapsedMs);
    }

    if (m_ctx.getOptions().optLevel != OptimizationLevel::O0)
    {
        bool mem2regModified = false;
        if (!runCheckedPassWithResult<MirMem2RegPass>(
                    "MirMem2RegPass", "MiddleEnd", func, &passManager, "Mem2Reg promotion failed", &mem2regModified, bCtx))
        {
            return false;
        }
        if (mem2regModified)
        {
            passManager.invalidateAnalysis();
        }
    }

    if (!runCheckedPass<NonSsaToSsaPass>(
                "NonSsaToSsaPass", "MiddleEnd", func, &passManager, "SSA construction failed", bCtx))
    {
        return false;
    }

    if (m_ctx.getOptions().optLevel != OptimizationLevel::O0)
    {
        bool modified = false;
        if (!runCheckedPassWithResult<MirCfgSimplifyPass>(
                    "MirCfgSimplifyPass", "MiddleEnd", func, &passManager, "CFG simplification failed", &modified, bCtx))
        {
            return false;
        }
        if (modified)
        {
            passManager.invalidateAnalysis();
        }

        bool middleEndChanged = false;
        modified = false;
        if (!runCheckedPassWithResult<MirGvnPass>(
                    "MirGvnPass", "MiddleEnd", func, &passManager, "GVN optimization failed", &modified, bCtx))
        {
            return false;
        }
        if (modified)
        {
            middleEndChanged = true;
            passManager.invalidateAnalysis();
        }

        if (m_ctx.getOptions().optLevel == OptimizationLevel::O2)
        {
            bool licmModified = false;
            if (!runCheckedPassWithResult<MirLicmPass>(
                        "MirLicmPass", "MiddleEnd", func, &passManager, "LICM optimization failed", &licmModified, bCtx))
            {
                return false;
            }
            if (licmModified)
            {
                middleEndChanged = true;
                passManager.invalidateAnalysis();

                bool postGvnModified = false;
                if (!runCheckedPassWithResult<MirGvnPass>(
                            "MirGvnPass", "MiddleEnd", func, &passManager, "Post-LICM GVN optimization failed", &postGvnModified, bCtx))
                {
                    return false;
                }
                if (postGvnModified)
                {
                    // Post-LICM GVN does not alter CFG edges; preserve CodeFlowAnalysisPass.
                    middleEndChanged = true;
                }
            }

            bool rotateModified = false;
            if (!runCheckedPassWithResult<MirLoopRotatePass>(
                        "MirLoopRotatePass", "MiddleEnd", func, &passManager, "Loop rotation failed", &rotateModified, bCtx))
            {
                return false;
            }
            if (rotateModified)
            {
                middleEndChanged = true;
                passManager.invalidateAnalysis();
            }

            bool ivsrModified = false;
            if (!runCheckedPassWithResult<MirIndVarStrengthReducePass>(
                        "MirIndVarStrengthReducePass", "MiddleEnd", func, &passManager, "IVSR optimization failed", &ivsrModified, bCtx))
            {
                return false;
            }
            if (ivsrModified)
            {
                // IVSR only inserts PHIs and arithmetic in existing header/preheader/latch blocks;
                // CFG edges are unchanged so CodeFlowAnalysisPass remains valid.
                middleEndChanged = true;
            }
        }

        modified = false;
        if (!runCheckedPassWithResult<MirPeepholePass>(
                    "MirPeepholePass", "MiddleEnd", func, &passManager, "Generic peephole optimization failed", &modified, bCtx))
        {
            return false;
        }
        if (modified)
        {
            middleEndChanged = true;
            passManager.invalidateAnalysis();
        }

        if (middleEndChanged)
        {
            modified = false;
            if (!runCheckedPassWithResult<MirCfgSimplifyPass>(
                        "MirCfgSimplifyPass", "MiddleEnd", func, &passManager, "Post-peephole CFG simplification failed", &modified, bCtx))
            {
                return false;
            }
            if (modified)
            {
                passManager.invalidateAnalysis();
            }
        }
        passManager.getAnalysis<CodeFlowAnalysisPass>(bCtx);

        if (!runCheckedPass<LivenessAnalysisPass>(
                    "LivenessAnalysisPass", "MiddleEnd", func, &passManager, "Liveness analysis update failed", bCtx))
        {
            return false;
        }
    }

    return true;
}

bool CompilationPipeline::runLegalizationPasses(MirFunction *func, MirPassManager &passManager)
{
    MirBuilderContext *bCtx = m_ctx.getBuilderContext();
    TargetDesc *targetDesc = m_ctx.getTargetDesc();
    passManager.invalidateAnalysis();

    if (!runCheckedPass<MirFunctionSignatureLegalizerPass>(
                "MirFunctionSignatureLegalizerPass",
                "Legalization",
                func,
                &passManager,
                "Function signature legalization failed",
                bCtx,
                targetDesc))
    {
        return false;
    }

    if (!runCheckedPass<MirLegalizerPass>(
                "MirLegalizerPass", "Legalization", func, &passManager, "Operation legalization failed", bCtx, targetDesc))
    {
        return false;
    }

    return true;
}

bool CompilationPipeline::runTargetLoweringPasses(MirFunction *func, MirPassManager &passManager)
{
    MirBuilderContext *bCtx = m_ctx.getBuilderContext();
    TargetDesc *targetDesc = m_ctx.getTargetDesc();
    passManager.invalidateAnalysis();

    if (!runCheckedPass<MirAbiLowererPass>(
                "MirAbiLowererPass", "TargetLowering", func, &passManager, "ABI lowering failed", bCtx))
    {
        return false;
    }

    if (!runCheckedPass<MirInstructionSelectorPass>(
                "MirInstructionSelectorPass", "TargetLowering", func, &passManager, "Instruction selection failed", bCtx, targetDesc))
    {
        return false;
    }

    const bool isO0 = (m_ctx.getOptions().optLevel == OptimizationLevel::O0);
    const bool enableCoalescing = !isO0;
    const RegAllocStrategyKind raStrategy =
            isO0 ? RegAllocStrategyKind::LinearScan : RegAllocStrategyKind::GraphColoring;
    if (!runCheckedPass<MirRegisterAllocatorPass>(
                "MirRegisterAllocatorPass",
                "TargetLowering",
                func,
                &passManager,
                "Register allocation failed",
                bCtx,
                targetDesc,
                enableCoalescing,
                raStrategy))
    {
        return false;
    }

    if (!runCheckedPass<MirFrameLowererPass>(
                "MirFrameLowererPass", "TargetLowering", func, &passManager, "Frame lowering failed", bCtx, targetDesc))
    {
        return false;
    }

    if (m_ctx.getOptions().optLevel != OptimizationLevel::O0)
    {
        if (!runCheckedPass<MirBlockLayoutPass>(
                    "MirBlockLayoutPass", "TargetLowering", func, &passManager, "Block layout optimization failed", bCtx))
        {
            return false;
        }

        if (!runCheckedPass<MirTargetPeepholePass>(
                    "MirTargetPeepholePass", "TargetLowering", func, &passManager, "Target peephole optimization failed", bCtx, targetDesc))
        {
            return false;
        }
    }

    return true;
}

std::string CompilationPipeline::dumpCurrentMir() const
{
    MirDumpFormatter formatter;
    return dumpFunctions(m_ctx.getBuilderContext(), formatter);
}

std::string CompilationPipeline::dumpAssembly() const
{
    AssemblyDumpFormatter formatter;
    return dumpFunctions(m_ctx.getBuilderContext(), formatter);
}

} // namespace EzCompiler

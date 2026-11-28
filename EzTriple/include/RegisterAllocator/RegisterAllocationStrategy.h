#ifndef EZTRIPLE_REGISTER_ALLOCATION_STRATEGY_H
#define EZTRIPLE_REGISTER_ALLOCATION_STRATEGY_H

#include "EzTripleCommon.h"
#include <memory>

class MirBuilderContext;
class MirFunction;
class MirPassManager;
class MirRegisterAllocator;
class RegisterAllocatorCtx;
class TargetDesc;

/**
 * Selects the register allocation algorithm for a function.
 */
enum class RegAllocStrategyKind
{
    GraphColoring, ///< Full Chaitin-Briggs iterative graph coloring (-O1/-O2/-Os).
    LinearScan     ///< Fast single-pass linear-scan allocation (-O0).
};

/**
 * Strategy interface decoupling register allocation algorithms from MirRegisterAllocatorPass.
 */
class IRegisterAllocationStrategy
{
  public:
    virtual ~IRegisterAllocationStrategy() = default;

    /**
     * Allocates physical registers (and stack spill slots if needed) for func, rewriting all
     * virtual register operands to physical registers.
     */
    virtual bool allocate(MirFunction *func,
                          MirBuilderContext *ctx,
                          TargetDesc *targetDesc,
                          MirRegisterAllocator *regAllocator,
                          MirPassManager *passManager,
                          RegisterAllocatorCtx *raCtx) = 0;
};

/**
 * Iterative Chaitin-Briggs graph-coloring strategy with optional coalescing.
 */
class GraphColoringStrategy final : public IRegisterAllocationStrategy
{
  public:
    bool allocate(MirFunction *func,
                  MirBuilderContext *ctx,
                  TargetDesc *targetDesc,
                  MirRegisterAllocator *regAllocator,
                  MirPassManager *passManager,
                  RegisterAllocatorCtx *raCtx) override;
};

/**
 * Fast O(N log N) linear-scan register allocation strategy for -O0 compilation.
 */
class LinearScanStrategy final : public IRegisterAllocationStrategy
{
  public:
    bool allocate(MirFunction *func,
                  MirBuilderContext *ctx,
                  TargetDesc *targetDesc,
                  MirRegisterAllocator *regAllocator,
                  MirPassManager *passManager,
                  RegisterAllocatorCtx *raCtx) override;
};

/**
 * Factory helper creating the requested allocation strategy.
 */
std::unique_ptr<IRegisterAllocationStrategy> createRegisterAllocationStrategy(RegAllocStrategyKind kind);

#endif // EZTRIPLE_REGISTER_ALLOCATION_STRATEGY_H

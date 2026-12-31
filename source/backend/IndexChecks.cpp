#include "backend/IndexChecks.h"

#include <llvm/Analysis/AssumptionCache.h>
#include <llvm/Analysis/LoopInfo.h>
#include <llvm/Analysis/LoopIterator.h>
#include <llvm/Analysis/ScalarEvolution.h>
#include <llvm/Analysis/ScalarEvolutionExpressions.h>
#include <llvm/Analysis/ValueTracking.h>
#include <llvm/IR/Dominators.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/MDBuilder.h>
#include <llvm/IR/Operator.h>
#include <llvm/IR/PatternMatch.h>
#include <llvm/Transforms/Utils/BasicBlockUtils.h>
#include <llvm/Transforms/Utils/Cloning.h>
#include <llvm/Transforms/Utils/Local.h>
#include <llvm/Transforms/Utils/LoopSimplify.h>
#include <llvm/Transforms/Utils/LoopUtils.h>
#include <llvm/Transforms/Utils/ScalarEvolutionExpander.h>

#include <algorithm>
#include <optional>
#include <vector>

namespace tempra
{

namespace
{

using namespace llvm;
namespace match = llvm::PatternMatch;

/// Loops with fewer rounds are not worth a question in front of them.
constexpr unsigned FewestRounds = 16;
constexpr size_t MostQuestions = 6;
constexpr size_t MostInstructions = 400;

/// Indexes start + n * step, which must be below the limit. They differ only in a constant
/// that is added, from `lowest` to `highest`.
struct Range
{
    const SCEV* start;
    const SCEV* step;
    const SCEV* limit; ///< With 128 bits, like everything that is compared.
    const SCEV* rounds; ///< How often the index is increased at most.
    APInt lowest;
    APInt highest;
    bool isDownward; ///< Then the step is what is taken away.
};

class LoopVersion
{
public:
    LoopVersion(Loop& loop, ScalarEvolution& numbers, DominatorTree& tree, LoopInfo& loops)
        : loop(loop), numbers(numbers), tree(tree), loops(loops), wide(Type::getInt128Ty(loop.getHeader()->getContext()))
    {
    }

    bool make()
    {
        if (!loop.isLoopSimplifyForm() || !loop.isSafeToClone() || isTooLarge() || !findEnd())
        {
            return false;
        }
        SmallVector<BasicBlock*> exiting;
        loop.getExitingBlocks(exiting);
        for (BasicBlock* block : exiting)
        {
            if (std::optional<bool> stays = continuation(block); stays && addChecks(block, *stays))
            {
                checks.emplace_back(block, *stays);
            }
        }
        if (checks.empty() || ranges.size() + questions.size() > MostQuestions)
        {
            return false;
        }
        for (const Range& range : ranges)
        {
            ask(range);
        }
        SCEVExpander expander(numbers, "index");
        const Instruction* const place = loop.getLoopPreheader()->getTerminator();
        for (const auto& [left, right] : questions)
        {
            if (!expander.isSafeToExpandAt(left, place) || !expander.isSafeToExpandAt(right, place))
            {
                return false;
            }
        }
        split(expander);
        return true;
    }

private:
    Loop& loop;
    ScalarEvolution& numbers;
    DominatorTree& tree;
    LoopInfo& loops;
    Type* const wide;
    BasicBlock* endBlock = nullptr; ///< Where the loop ends when nothing is wrong.
    const SCEV* rounds = nullptr; ///< How often it comes back from there.
    std::vector<Range> ranges;
    std::vector<std::pair<const SCEV*, const SCEV*>> questions; ///< The first has to be less than the second.
    std::vector<std::pair<BasicBlock*, bool>> checks; ///< With the condition that stays in the loop.

    bool isTooLarge() const
    {
        size_t count = 0;
        for (const BasicBlock* block : loop.blocks())
        {
            count += block->size();
        }
        return count > MostInstructions;
    }

    /// Whether the program stops there.
    static bool stops(const BasicBlock* block)
    {
        for (int steps = 0; block != nullptr && steps < 3; ++steps)
        {
            if (isa<UnreachableInst>(block->getTerminator()))
            {
                return true;
            }
            block = block->getSingleSuccessor();
        }
        return false;
    }

    /// The condition with which a check stays in the loop. Nothing if this is no check.
    std::optional<bool> continuation(const BasicBlock* block) const
    {
        const auto* branch = dyn_cast<CondBrInst>(block->getTerminator());
        if (branch == nullptr)
        {
            return std::nullopt;
        }
        const bool stays = loop.contains(branch->getSuccessor(0));
        if (stays == loop.contains(branch->getSuccessor(1)) || !stops(branch->getSuccessor(stays ? 1 : 0)))
        {
            return std::nullopt;
        }
        return stays;
    }

    const SCEV* widen(const SCEV* number) { return numbers.getNoopOrZeroExtend(number, wide); }

    /// Whether a number of rounds is known and has no more bits. With 64, a step times the rounds and
    /// the index at the start still fit into 128 bits.
    bool isNumber(const SCEV* count, unsigned most) const
    {
        return !isa<SCEVCouldNotCompute>(count) && count->getType()->isIntegerTy() && numbers.getTypeSizeInBits(count->getType()) <= most;
    }

    /// Finds the end of the loop whose number of rounds is known in front of it.
    bool findEnd()
    {
        SmallVector<BasicBlock*> exiting;
        loop.getExitingBlocks(exiting);
        BasicBlock* const latch = loop.getLoopLatch();
        for (BasicBlock* block : exiting)
        {
            if (!tree.dominates(block, latch) || (block != latch && continuation(block)) || (endBlock != nullptr && block != latch))
            {
                continue;
            }
            const SCEV* count = numbers.getExitCount(&loop, block);
            if (isNumber(count, 64))
            {
                endBlock = block;
                rounds = count;
            }
        }
        if (endBlock == nullptr || (endBlock == latch && continuation(latch)))
        {
            return false;
        }
        const auto* constant = dyn_cast<SCEVConstant>(rounds);
        return constant == nullptr || constant->getAPInt().uge(FewestRounds);
    }

    /// Splits a condition into comparisons that all have to hold. False if one of them is unknown.
    bool addChecks(BasicBlock* block, bool stays)
    {
        const std::vector<Range> before = ranges;
        // In the last round, what stands behind the end of the loop does not run.
        const SCEV* most = widen(rounds);
        if (endBlock != block && tree.dominates(endBlock, block))
        {
            most = numbers.getMinusSCEV(most, numbers.getOne(wide));
        }
        if (addCondition(cast<CondBrInst>(block->getTerminator())->getCondition(), stays, most))
        {
            return true;
        }
        ranges = before;
        // LLVM may know another way to say when it stops.
        const SCEV* end = numbers.getExitCount(&loop, block);
        if (!isNumber(end, 128))
        {
            return false;
        }
        questions.emplace_back(most, widen(end));
        return true;
    }

    bool addCondition(Value* condition, bool isWanted, const SCEV* most)
    {
        Value* first = nullptr;
        Value* second = nullptr;
        if (match::match(condition, match::m_Not(match::m_Value(first))))
        {
            return addCondition(first, !isWanted, most);
        }
        if (isWanted ? match::match(condition, match::m_LogicalAnd(match::m_Value(first), match::m_Value(second)))
                     : match::match(condition, match::m_LogicalOr(match::m_Value(first), match::m_Value(second))))
        {
            return addCondition(first, isWanted, most) && addCondition(second, isWanted, most);
        }
        auto* comparison = dyn_cast<ICmpInst>(condition);
        if (comparison == nullptr || !comparison->getOperand(0)->getType()->isIntegerTy())
        {
            return false;
        }
        CmpInst::Predicate predicate = isWanted ? comparison->getPredicate() : comparison->getInversePredicate();
        const SCEV* index = numbers.getSCEV(comparison->getOperand(0));
        const SCEV* limit = numbers.getSCEV(comparison->getOperand(1));
        if (predicate == CmpInst::ICMP_UGT)
        {
            std::swap(index, limit);
            predicate = CmpInst::ICMP_ULT;
        }
        const unsigned bits = numbers.getTypeSizeInBits(index->getType());
        if ((predicate == CmpInst::ICMP_SGT && limit->isAllOnesValue()) || (predicate == CmpInst::ICMP_SGE && limit->isZero()))
        {
            // Not below zero: the same as below the first number that has no place.
            limit = numbers.getConstant(APInt::getOneBitSet(bits, bits - 1));
        }
        else if (predicate != CmpInst::ICMP_ULT)
        {
            return false;
        }
        return bits <= 64 && numbers.isLoopInvariant(limit, &loop) && addRange(index, widen(limit), most);
    }

    bool addRange(const SCEV* index, const SCEV* limit, const SCEV* most)
    {
        // An index with fewer bits must not get beyond those.
        if (const auto* cast = dyn_cast<SCEVIntegralCastExpr>(index); cast != nullptr && !isa<SCEVTruncateExpr>(cast))
        {
            index = cast->getOperand();
            const unsigned bits = numbers.getTypeSizeInBits(index->getType()) - (isa<SCEVSignExtendExpr>(cast) ? 1 : 0);
            limit = numbers.getUMinExpr(limit, numbers.getConstant(APInt::getOneBitSet(128, bits)));
        }
        else
        {
            limit = numbers.getUMinExpr(limit, numbers.getConstant(APInt::getOneBitSet(128, numbers.getTypeSizeInBits(index->getType()))));
        }
        const SCEV* start = index;
        const SCEV* step = numbers.getZero(index->getType());
        if (const auto* sequence = dyn_cast<SCEVAddRecExpr>(index); sequence != nullptr && sequence->getLoop() == &loop && sequence->isAffine())
        {
            start = sequence->getStart();
            step = sequence->getStepRecurrence(numbers);
        }
        else if (!numbers.isLoopInvariant(index, &loop))
        {
            return false;
        }
        if (!numbers.isLoopInvariant(step, &loop) || !numbers.isLoopInvariant(start, &loop))
        {
            return false;
        }
        const auto* constant = dyn_cast<SCEVConstant>(step);
        const bool isDownward = constant != nullptr && constant->getAPInt().isNegative();
        step = isDownward ? numbers.getNegativeSCEV(step) : step;
        const unsigned bits = numbers.getTypeSizeInBits(start->getType());
        for (Range& range : ranges)
        {
            if (range.step != step || range.limit != limit || range.rounds != most || range.isDownward != isDownward ||
                range.start->getType() != start->getType())
            {
                continue;
            }
            if (const auto* distance = dyn_cast<SCEVConstant>(numbers.getMinusSCEV(start, range.start)))
            {
                range.lowest = APIntOps::smin(range.lowest, distance->getAPInt());
                range.highest = APIntOps::smax(range.highest, distance->getAPInt());
                return true;
            }
        }
        ranges.push_back({start, step, limit, most, APInt::getZero(bits), APInt::getZero(bits), isDownward});
        return true;
    }

    /// Adds the questions of a range. All is calculated with 128 bits, where nothing gets too large.
    void ask(const Range& range)
    {
        const SCEV* lowest = widen(numbers.getAddExpr(range.start, numbers.getConstant(range.lowest)));
        const SCEV* width = numbers.getConstant((range.highest - range.lowest).zext(128));
        const SCEV* distance = numbers.getMulExpr(widen(range.step), range.rounds);
        if (!range.isDownward)
        {
            questions.emplace_back(numbers.getAddExpr(lowest, width, distance), range.limit);
            return;
        }
        questions.emplace_back(numbers.getAddExpr(lowest, width), range.limit);
        questions.emplace_back(distance, numbers.getAddExpr(lowest, numbers.getOne(wide)));
    }

    void split(SCEVExpander& expander)
    {
        BasicBlock* const before = loop.getLoopPreheader();
        IRBuilder<> builder(before->getTerminator());
        Value* isGood = nullptr;
        for (const auto& [left, right] : questions)
        {
            Value* const first = expander.expandCodeFor(left, wide, before->getTerminator());
            Value* const second = expander.expandCodeFor(right, wide, before->getTerminator());
            builder.SetInsertPoint(before->getTerminator());
            Value* const isLess = builder.CreateICmpULT(first, second);
            isGood = isGood == nullptr ? isLess : builder.CreateAnd(isGood, isLess);
        }
        // In the loop, a check may stand behind a condition that is false when its limit has no value.
        isGood = builder.CreateFreeze(isGood);
        BasicBlock* const start = SplitBlock(before, before->getTerminator()->getIterator(), &tree, &loops);
        ValueToValueMapTy made;
        SmallVector<BasicBlock*> blocks;
        Loop* const fast = cloneLoopWithPreheader(start, before, &loop, made, ".checked", &loops, &tree, blocks);
        remapInstructionsInBlocks(blocks, made);
        // What is behind the loop gets its values from both.
        SmallVector<BasicBlock*> exits;
        loop.getUniqueExitBlocks(exits);
        for (BasicBlock* exit : exits)
        {
            for (PHINode& node : exit->phis())
            {
                for (unsigned i = 0, count = node.getNumIncomingValues(); i < count; ++i)
                {
                    if (loop.contains(node.getIncomingBlock(i)))
                    {
                        Value* const value = node.getIncomingValue(i);
                        const auto found = made.find(value);
                        node.addIncoming(found == made.end() ? value : &*found->second, cast<BasicBlock>(made[node.getIncomingBlock(i)]));
                    }
                }
            }
        }
        const uint32_t usual = 2000;
        MDNode* const weights = MDBuilder(before->getContext()).createBranchWeights(usual, 1);
        builder.SetInsertPoint(before->getTerminator());
        builder.CreateCondBr(isGood, cast<BasicBlock>(made[start]), start, weights);
        before->getTerminator()->eraseFromParent();
        for (const auto& [block, stays] : checks)
        {
            auto* const branch = cast<CondBrInst>(cast<BasicBlock>(made[block])->getTerminator());
            branch->setCondition(ConstantInt::getBool(branch->getContext(), stays));
            ConstantFoldTerminator(branch->getParent(), true);
        }
        // The other one hardly ever runs, so it stays small.
        addStringMetadataToLoop(&loop, "llvm.loop.vectorize.enable", 0);
        addStringMetadataToLoop(&loop, "llvm.loop.unroll.disable");
        tree.recalculate(*before->getParent());
        for (BasicBlock* block : make_early_inc_range(make_range(blocks.rbegin(), blocks.rend())))
        {
            if (block != fast->getHeader())
            {
                MergeBlockIntoPredecessor(block, nullptr, &loops);
            }
        }
        tree.recalculate(*before->getParent());
        numbers.forgetAllLoops();
    }
};

/// Lets a loop load in every round what it only needs in some of them, so that it can work with
/// vectors. That is only possible where nothing goes wrong: when the loop always uses the memory
/// right before and right behind it, or the same.
class EarlyLoads
{
public:
    EarlyLoads(Loop& loop, ScalarEvolution& numbers, DominatorTree& tree, LoopInfo& loops)
        : loop(loop), numbers(numbers), tree(tree), loops(loops), layout(loop.getHeader()->getDataLayout())
    {
    }

    bool make()
    {
        BasicBlock* const latch = loop.getLoopLatch();
        if (latch == nullptr || loop.getExitingBlock() != latch || !collect(latch) || late.empty())
        {
            return false;
        }
        for (LoadInst* load : late)
        {
            if (!isInside(load) || !canMove(load))
            {
                return false;
            }
        }
        for (LoadInst* load : late)
        {
            move(load);
        }
        return true;
    }

private:
    /// What is loaded or stored in each round.
    struct Access
    {
        const Value* object;
        const SCEV* address;
        uint64_t size;
    };

    Loop& loop;
    ScalarEvolution& numbers;
    DominatorTree& tree;
    LoopInfo& loops;
    const DataLayout& layout;
    std::vector<Access> accesses;
    std::vector<LoadInst*> late; ///< From the front of the loop to its end.

    /// False if something is in the way that has to stay under its condition.
    bool collect(const BasicBlock* latch)
    {
        LoopBlocksRPO order(&loop);
        order.perform(&loops);
        for (BasicBlock* block : order)
        {
            const bool isAlways = tree.dominates(block, latch);
            for (Instruction& each : *block)
            {
                auto* const load = dyn_cast<LoadInst>(&each);
                if (isAlways)
                {
                    // What stands behind a call that may not come back does not always run.
                    if (!isGuaranteedToTransferExecutionToSuccessor(&each))
                    {
                        return false;
                    }
                    if (Value* const address = const_cast<Value*>(getLoadStorePointerOperand(&each)))
                    {
                        if (const Value* object = objectOf(address))
                        {
                            accesses.push_back({object, numbers.getSCEV(address), layout.getTypeStoreSize(getLoadStoreType(&each))});
                        }
                    }
                }
                else if (load != nullptr && load->isSimple())
                {
                    late.push_back(load);
                }
                else if (each.mayHaveSideEffects() || each.mayReadFromMemory())
                {
                    return false;
                }
            }
        }
        return true;
    }

    /// Where the address comes from, if every step on the way stays inside of the same object.
    const Value* objectOf(const Value* address) const
    {
        while (const auto* step = dyn_cast<GEPOperator>(address))
        {
            if (!step->isInBounds())
            {
                return nullptr;
            }
            address = step->getPointerOperand();
        }
        return loop.isLoopInvariant(address) ? address : nullptr;
    }

    bool isInside(LoadInst* load)
    {
        const Value* const object = objectOf(load->getPointerOperand());
        const SCEV* const address = numbers.getSCEV(load->getPointerOperand());
        const auto size = static_cast<int64_t>(layout.getTypeStoreSize(load->getType()).getFixedValue());
        bool isBefore = false;
        bool isBehind = false;
        for (const Access& access : accesses)
        {
            const auto* distance = object == access.object ? dyn_cast<SCEVConstant>(numbers.getMinusSCEV(address, access.address)) : nullptr;
            if (distance != nullptr)
            {
                const int64_t bytes = distance->getAPInt().getSExtValue();
                isBefore |= bytes >= 0;
                isBehind |= bytes + size <= static_cast<int64_t>(access.size);
            }
        }
        return isBefore && isBehind;
    }

    /// The block that always runs and leads to this one.
    BasicBlock* targetOf(const LoadInst* load) const
    {
        BasicBlock* block = const_cast<LoadInst*>(load)->getParent();
        while (!tree.dominates(block, loop.getLoopLatch()))
        {
            block = tree.getNode(block)->getIDom()->getBlock();
        }
        return block;
    }

    /// Whether only values are on the way, and their operands are there early enough.
    bool canMove(const LoadInst* load) const
    {
        BasicBlock* const target = targetOf(load);
        SmallVector<const Instruction*> needed = {load};
        for (size_t i = 0; i < needed.size(); ++i)
        {
            for (const Value* operand : needed[i]->operands())
            {
                const auto* from = dyn_cast<Instruction>(operand);
                if (from == nullptr || tree.dominates(from->getParent(), target))
                {
                    continue;
                }
                // Another load is moved before this one.
                if (needed.size() > 16 || isa<PHINode>(from) || (!isa<LoadInst>(from) && !isSafeToSpeculativelyExecute(from)))
                {
                    return false;
                }
                needed.push_back(from);
            }
        }
        return true;
    }

    void move(Instruction* instruction) const
    {
        move(instruction, targetOf(cast<LoadInst>(instruction))->getTerminator());
    }

    void move(Instruction* instruction, Instruction* place) const
    {
        if (tree.dominates(instruction->getParent(), place->getParent()))
        {
            return;
        }
        for (const Use& operand : instruction->operands())
        {
            if (auto* const from = dyn_cast<Instruction>(operand))
            {
                move(from, place);
            }
        }
        instruction->moveBefore(place->getIterator());
        instruction->dropUBImplyingAttrsAndMetadata();
    }
};

} // namespace

PreservedAnalyses IndexCheckPass::run(Function& function, FunctionAnalysisManager& analyses)
{
    if (function.hasOptSize())
    {
        return PreservedAnalyses::all();
    }
    LoopInfo& loops = analyses.getResult<LoopAnalysis>(function);
    if (loops.empty())
    {
        return PreservedAnalyses::all();
    }
    DominatorTree& tree = analyses.getResult<DominatorTreeAnalysis>(function);
    ScalarEvolution& numbers = analyses.getResult<ScalarEvolutionAnalysis>(function);
    AssumptionCache& assumptions = analyses.getResult<AssumptionAnalysis>(function);
    std::vector<Loop*> innermost;
    for (Loop* loop : loops.getLoopsInPreorder())
    {
        if (loop->isInnermost())
        {
            innermost.push_back(loop);
        }
    }
    bool isChanged = false;
    for (Loop* loop : innermost)
    {
        isChanged |= simplifyLoop(loop, &tree, &loops, &numbers, &assumptions, nullptr, false);
        isChanged |= formLCSSARecursively(*loop, tree, &loops, &numbers);
        isChanged |= LoopVersion(*loop, numbers, tree, loops).make();
    }
    for (Loop* loop : loops.getLoopsInPreorder())
    {
        isChanged |= loop->isInnermost() && EarlyLoads(*loop, numbers, tree, loops).make();
    }
    return isChanged ? PreservedAnalyses::none() : PreservedAnalyses::all();
}

} // namespace tempra

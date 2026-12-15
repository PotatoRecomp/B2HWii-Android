using System;
using System.Collections.Generic;
using System.Linq;
using Translator.Core.Analysis.Representation;
using Translator.Core.Analysis.Ssa;
using Translator.Core.CodeGen;
using Translator.Core.Ir;
using Translator.Core.Representation;
using Xunit;

namespace Translator.Tests;

/// <summary>
/// CxxLinearCodeGenerator.StackRestoredNonvolatileFprMask: a non-leaf body that saves f30/f31 in its
/// prologue and reloads them from the same slots before every return leaves them out of its FPR
/// write mask (the caller's guard); each way of breaking that discipline keeps them in.
/// </summary>
public class StackRestoredFprProofCodeGenTests
{
    private const uint F30F31 = 0xC0000000u;

    private static IrInstruction[] Prologue(int frame = 0x40) => new IrInstruction[]
    {
        new IrStore(new IrAddress("r1", -frame), IrValue.Register("r1"), 4),
        new IrBinary("r1", IrValue.Register("r1"), IrValue.Imm(-frame), "add"),
        new IrStore(new IrAddress("r1", 0x30), IrValue.Register("f31"), 8),
        new IrBinary("save31_ps", IrValue.Register("r1"), IrValue.Imm(0x38), "add"),
        new IrCall(string.Empty, "PPC_PsqSt", new[]
        {
            IrValue.Register("save31_ps"), IrValue.Register("f31"), IrValue.Imm(0), IrValue.Imm(0)
        }),
        new IrStore(new IrAddress("r1", 0x20), IrValue.Register("f30"), 8),
    };

    private static IrInstruction[] Body() => new IrInstruction[]
    {
        new IrCall("f31", "PPC_PsAdd", new[] { IrValue.Register("f1"), IrValue.Register("f2") }),
        new IrBinary("f30", IrValue.Register("f1"), IrValue.Register("f2"), "mul"),
        new IrBinary("r3", IrValue.Register("r1"), IrValue.Imm(8), "add"),
        new IrStore(new IrAddress("r3", 4), IrValue.Register("r0"), 4),
        new IrAssign("lr", IrValue.Imm(0x80001010)),
        new IrCall(string.Empty, "0x80002000", new[] { IrValue.Register("r3"), IrValue.Register("f1") }),
    };

    private static IrInstruction[] Epilogue(int frame = 0x40, int f31Slot = 0x30) => new IrInstruction[]
    {
        new IrBinary("restore31_ps", IrValue.Register("r1"), IrValue.Imm(0x38), "add"),
        new IrCall("f31", "PPC_PsqL", new[] { IrValue.Register("restore31_ps"), IrValue.Imm(0), IrValue.Imm(0) }),
        new IrLoad("f31", new IrAddress("r1", f31Slot), 8),
        new IrLoad("f30", new IrAddress("r1", 0x20), 8),
        new IrBinary("r1", IrValue.Register("r1"), IrValue.Imm(frame), "add"),
        new IrReturn(null),
    };

    private static uint Mask(IrFunction function, bool proof = true, IReadOnlySet<uint>? lrContinuationCallTargets = null)
    {
        var names = function.Blocks.SelectMany(static block => block.Instructions)
            .SelectMany(static instruction => IrRegisterDataFlow.Definitions(instruction)
                .Concat(IrRegisterDataFlow.Uses(instruction)))
            .Where(static name => !string.IsNullOrEmpty(name))
            .Distinct(StringComparer.Ordinal);
        var types = new RepresentationEnvironment(names.ToDictionary(
            static name => name,
            static name => name.StartsWith('f') ? ValueRepresentation.Float64 : ValueRepresentation.UInt32,
            StringComparer.Ordinal));
        var result = new CxxLinearCodeGenerator().EmitWithFacts(
            0x80001000,
            new SsaTransformer().Convert(function),
            new FunctionAbiClassification(function.Name, ValueRepresentation.Void),
            types,
            lrContinuationCallTargets: lrContinuationCallTargets,
            enableLeafAbiSpillElision: true,
            enableStackRestoredFprProof: proof);
        return result.Registration!.NonvolatileFprWriteMask;
    }

    private static uint MaskWithContinuations(IrFunction function, IReadOnlySet<uint> lrContinuationCallTargets) =>
        Mask(function, proof: true, lrContinuationCallTargets);

    private static IrFunction Straight(params IrInstruction[][] parts) =>
        new("fpr_restore", "entry", new[] { new IrBasicBlock("entry", parts.SelectMany(static part => part).ToArray()) });

    [Fact]
    public void PrologueSaveAndEpilogueRestoreLeaveTheGuardOut()
    {
        Assert.Equal(F30F31, Mask(Straight(Prologue(), Body(), Epilogue()), proof: false));
        Assert.Equal(0u, Mask(Straight(Prologue(), Body(), Epilogue())));
    }

    [Fact]
    public void BackChainEpilogueStillMatchesTheSlots()
    {
        // lwz r1, 0(r1) instead of addi r1, r1, frame: the restored r1 is the one the stwu stored.
        var epilogue = Epilogue().ToList();
        epilogue.Insert(epilogue.Count - 2, new IrLoad("r1", new IrAddress("r1", 0), 4));
        epilogue.RemoveAt(epilogue.Count - 2);
        Assert.Equal(0u, Mask(Straight(Prologue(), Body(), epilogue.ToArray())));
    }

    [Fact]
    public void EveryReturnPathMustRestore()
    {
        // An early return after f31 is written but before the epilogue.
        var function = new IrFunction("fpr_restore", "entry", new[]
        {
            new IrBasicBlock("entry", Prologue().Concat(Body()).Concat(new IrInstruction[]
            {
                new IrSetCrField(0, IrValue.Register("r3"), IrValue.Imm(0), false),
                new IrBranch("beq", "early", "epilogue"),
            }).ToArray()),
            new IrBasicBlock("early", new IrInstruction[]
            {
                new IrLoad("f30", new IrAddress("r1", 0x20), 8),
                new IrBinary("r1", IrValue.Register("r1"), IrValue.Imm(0x40), "add"),
                new IrReturn(null),
            }),
            new IrBasicBlock("epilogue", Epilogue()),
        });
        Assert.Equal(0x80000000u, Mask(function));
    }

    [Fact]
    public void EarlyReturnBeforeTheWritesNeedsNoRestore()
    {
        var function = new IrFunction("fpr_restore", "entry", new[]
        {
            new IrBasicBlock("entry", new IrInstruction[]
            {
                new IrSetCrField(0, IrValue.Register("r3"), IrValue.Imm(0), false),
                new IrBranch("beq", "out", "frame"),
            }),
            new IrBasicBlock("out", new IrInstruction[] { new IrReturn(null) }),
            new IrBasicBlock("frame", Prologue().Concat(Body()).Concat(Epilogue()).ToArray()),
        });
        Assert.Equal(0u, Mask(function));
    }

    [Fact]
    public void ALoopKeepsTheProof()
    {
        var function = new IrFunction("fpr_restore", "entry", new[]
        {
            new IrBasicBlock("entry", Prologue().Concat(new IrInstruction[]
            {
                new IrBinary("r31", IrValue.Register("r1"), IrValue.Imm(8), "add"),
                new IrJump("loop"),
            }).ToArray()),
            new IrBasicBlock("loop", Body().Concat(new IrInstruction[]
            {
                // A pointer walking a local array: unknown offset at the loop head, trusted.
                new IrStore(new IrAddress("r31", 0), IrValue.Register("r0"), 4),
                new IrBinary("r31", IrValue.Register("r31"), IrValue.Imm(4), "add"),
                new IrSetCrField(0, IrValue.Register("r31"), IrValue.Imm(0), false),
                new IrBranch("bne", "loop", "exit"),
            }).ToArray()),
            new IrBasicBlock("exit", Epilogue()),
        });
        Assert.Equal(0u, Mask(function));
    }

    [Fact]
    public void AWriteAfterTheRestoreKeepsTheGuard()
    {
        var epilogue = Epilogue().ToList();
        epilogue.Insert(epilogue.Count - 2, new IrAssign("f31", IrValue.Register("f1")));
        Assert.Equal(0x80000000u, Mask(Straight(Prologue(), Body(), epilogue.ToArray())));
    }

    [Fact]
    public void ARestoreFromAnotherSlotKeepsTheGuard()
    {
        Assert.Equal(0x80000000u, Mask(Straight(Prologue(), Body(), Epilogue(f31Slot: 0x28))));
    }

    [Fact]
    public void AStoreOverTheSlotKeepsTheGuard()
    {
        var body = Body().Append(new IrStore(new IrAddress("r1", 0x34), IrValue.Register("r0"), 4)).ToArray();
        Assert.Equal(0x80000000u, Mask(Straight(Prologue(), body, Epilogue())));
    }

    [Fact]
    public void APsqStoreOverTheSlotKeepsTheGuard()
    {
        var body = Body().Concat(new IrInstruction[]
        {
            new IrBinary("over", IrValue.Register("r1"), IrValue.Imm(0x1C), "add"),
            new IrCall(string.Empty, "PPC_PsqSt", new[]
            {
                IrValue.Register("over"), IrValue.Register("f1"), IrValue.Imm(0), IrValue.Imm(0)
            }),
        }).ToArray();
        Assert.Equal(0x40000000u, Mask(Straight(Prologue(), body, Epilogue())));
    }

    [Fact]
    public void ASaveOfAnAlreadyChangedValueKeepsTheGuard()
    {
        var prologue = Prologue().ToList();
        prologue.Insert(2, new IrAssign("f31", IrValue.Register("f1")));
        Assert.Equal(0x80000000u, Mask(Straight(prologue.ToArray(), Body(), Epilogue())));
    }

    [Fact]
    public void AnUnbalancedFrameKeepsTheGuard()
    {
        // r1 moved by a different amount on one path: the epilogue's r1+0x30 is not the save slot.
        var function = new IrFunction("fpr_restore", "entry", new[]
        {
            new IrBasicBlock("entry", Prologue().Concat(Body()).Concat(new IrInstruction[]
            {
                new IrSetCrField(0, IrValue.Register("r3"), IrValue.Imm(0), false),
                new IrBranch("beq", "shift", "epilogue"),
            }).ToArray()),
            new IrBasicBlock("shift", new IrInstruction[]
            {
                new IrBinary("r1", IrValue.Register("r1"), IrValue.Imm(-0x10), "add"),
                new IrJump("epilogue"),
            }),
            new IrBasicBlock("epilogue", Epilogue()),
        });
        Assert.Equal(F30F31, Mask(function));
    }

    [Fact]
    public void AStackAddressGivenToAMemoryHelperKeepsTheGuard()
    {
        var body = Body().Concat(new IrInstruction[]
        {
            new IrBinary("block", IrValue.Register("r1"), IrValue.Imm(0x20), "add"),
            new IrCall(string.Empty, "memset_zero_32", new[] { IrValue.Register("block") }),
        }).ToArray();
        Assert.Equal(F30F31, Mask(Straight(Prologue(), body, Epilogue())));
    }

    [Fact]
    public void AStringStoreKeepsTheGuard()
    {
        var body = Body().Append(new IrCall(string.Empty, "PPC_Stswi", new[]
        {
            IrValue.Register("r3"), IrValue.Register("r5"), IrValue.Imm(8)
        })).ToArray();
        Assert.Equal(F30F31, Mask(Straight(Prologue(), body, Epilogue())));
    }

    [Fact]
    public void AnLrContinuationCallKeepsTheGuard()
    {
        // The body's call to 0x80002000 continues at another address (a setjmp-like return).
        var function = Straight(Prologue(), Body(), Epilogue());
        Assert.Equal(0u, Mask(function));
        Assert.Equal(F30F31, MaskWithContinuations(function, new HashSet<uint> { 0x80002000 }));
    }
}

using System;
using System.Collections.Generic;
using System.Linq;
using Translator.Core.Analysis.Ssa;
using Translator.Core.Ir;

namespace Translator.Core.CodeGen;

public sealed partial class CxxLinearCodeGenerator
{
    /// <summary>
    /// The nonvolatile FPRs a body restores itself, the way CodeWarrior's prologue and epilogue do
    /// (<c>stfd fN, d(r1)</c> [+ <c>psq_st</c>] on entry, [<c>psq_l</c> +] <c>lfd fN, d(r1)</c> before
    /// <c>blr</c>): on every path to every return, the last write of fN is an 8-byte load from the
    /// stack slot an 8-byte store filled with fN's entry value, at the same address relative to the
    /// entry r1. Such a register leaves the body with its entry bits (an lfd copies the 64 bits the
    /// stfd wrote, whatever they held), so the caller's FPR guard, which puts those bits back after the
    /// call, has nothing left to do for it: the guard mask is only for registers the body may leave
    /// changed. Non-leaf bodies are the point (single-return leaves already lose their spill in
    /// <see cref="ElideLeafStackFprSaveRestore"/>).
    ///
    /// A forward dataflow over the CFG, by architectural register: which f14-f31 still hold their entry
    /// value, which registers hold an address at a known offset from the entry r1 (or some unknown
    /// offset: tainted), and which 8-byte stack slots hold which entry FPR (plus 4-byte slots holding a
    /// stack address, for the <c>lwz r1, 0(r1)</c> epilogue). The body's own stores and psq stores to a
    /// known stack offset kill what they overlap, any other helper given a stack address (dcbz, stwbrx,
    /// stfiwx, stwcx.) kills every slot, a guest call kills the callee's LR save word at r1+4 (the only
    /// part of this frame the ABI lets a callee write). Calls keep f14-f31 (the callee is guarded or
    /// restores them itself, which is what this proves). Stores through any other register, a pointer
    /// walking a local array included, are taken not to reach the save area, exactly as for the r14-r31
    /// saves next to it, which the translated code restores from the same frame with no guard: a guest
    /// store that did would make the epilogue's lfd read what the console's would read. Anything not
    /// modelled (string stores and loads, an indirect jump without a table, a branch out of the body, an
    /// LR-continuation call, no return at all) proves nothing.
    /// </summary>
    private static uint StackRestoredNonvolatileFprMask(
        IrFunction func,
        IReadOnlySet<uint> lrContinuationCallTargets)
    {
        var labels = new HashSet<string>(func.Blocks.Select(static block => block.Label), StringComparer.OrdinalIgnoreCase);
        var hasReturn = false;
        foreach (var block in func.Blocks)
        {
            foreach (var instruction in block.Instructions)
            {
                switch (instruction)
                {
                    case IrReturn:
                        hasReturn = true;
                        break;
                    case IrBranch branch when !labels.Contains(branch.TrueLabel) || !labels.Contains(branch.FalseLabel):
                    case IrJump jump when !labels.Contains(jump.TargetLabel):
                    case IrIndirectJump:
                    case IrJumpTable table when table.Cases.Any(@case => !labels.Contains(@case.TargetLabel)):
                        return 0;
                    case IrCall call when call.Target is "PPC_Lswi" or "PPC_Lswx" or "PPC_Stswi" or "PPC_Stswx":
                        return 0;
                    case IrCall call when GuestTargetParser.TryParseAddress(call.Target, out var target) &&
                                          lrContinuationCallTargets.Contains(target):
                        return 0;
                    case IrResolveGuestMemoryRange or IrResolvedLoad or IrResolvedStore or IrResolvedPsqLoad or
                        IrResolvedPsqStore or IrResolvedLoadPair or IrResolvedStorePair:
                        // Only the body before range lowering is analysed.
                        return 0;
                }
            }
        }

        if (!hasReturn)
            return 0;

        var cfg = IrCfg.Build(func);
        var states = new Dictionary<string, FprRestoreState>(StringComparer.OrdinalIgnoreCase)
        {
            [func.EntryLabel] = FprRestoreState.AtEntry()
        };
        var worklist = new Queue<string>();
        var queued = new HashSet<string>(StringComparer.OrdinalIgnoreCase) { func.EntryLabel };
        worklist.Enqueue(func.EntryLabel);
        var restoredAtEveryReturn = kPpcAllNonvolatileFprMaskTranslator;
        var visits = 0;
        while (worklist.Count > 0)
        {
            var label = worklist.Dequeue();
            queued.Remove(label);
            // A lattice of finite height converges well before this; a body that did not is left alone.
            if (++visits > 64 * Math.Max(1, func.Blocks.Count))
                return 0;
            var state = states[label].Clone();
            foreach (var instruction in cfg.Blocks[label].Instructions)
            {
                if (instruction is IrReturn)
                    restoredAtEveryReturn &= state.EntryFprs;
                state.Apply(instruction);
            }

            foreach (var successor in cfg.Successors(label))
            {
                if (!states.TryGetValue(successor, out var existing))
                {
                    states[successor] = state.Clone();
                }
                else if (!existing.MeetWith(state))
                {
                    continue;
                }

                if (queued.Add(successor))
                    worklist.Enqueue(successor);
            }
        }

        return restoredAtEveryReturn;
    }

    private const uint kPpcAllNonvolatileFprMaskTranslator = 0xFFFFC000u;

    private sealed class FprRestoreState
    {
        // Registers (architectural base names, or temporaries by their own name) holding a stack address:
        // a known offset from the entry r1, or tainted (stack-derived, offset unknown). Absent: not a
        // stack address.
        private Dictionary<string, int?> _stackAddresses = new(StringComparer.OrdinalIgnoreCase);
        // 8-byte slots (offset from the entry r1) holding the entry value of one FPR.
        private Dictionary<int, int> _fprSlots = new();
        // 4-byte slots holding a known stack address (the back chain stwu writes).
        private Dictionary<int, int> _addressSlots = new();

        public uint EntryFprs { get; private set; }

        public static FprRestoreState AtEntry()
        {
            var state = new FprRestoreState { EntryFprs = kPpcAllNonvolatileFprMaskTranslator };
            state._stackAddresses["r1"] = 0;
            return state;
        }

        public FprRestoreState Clone() => new()
        {
            _stackAddresses = new Dictionary<string, int?>(_stackAddresses, StringComparer.OrdinalIgnoreCase),
            _fprSlots = new Dictionary<int, int>(_fprSlots),
            _addressSlots = new Dictionary<int, int>(_addressSlots),
            EntryFprs = EntryFprs
        };

        /// <summary>Meets <paramref name="other"/> into this state; true when this state changed.</summary>
        public bool MeetWith(FprRestoreState other)
        {
            var changed = false;
            var entry = EntryFprs & other.EntryFprs;
            if (entry != EntryFprs)
            {
                EntryFprs = entry;
                changed = true;
            }

            foreach (var name in _stackAddresses.Keys.Union(other._stackAddresses.Keys, StringComparer.OrdinalIgnoreCase).ToArray())
            {
                var mine = _stackAddresses.TryGetValue(name, out var a);
                var theirs = other._stackAddresses.TryGetValue(name, out var b);
                // A stack address on one path only, or two different offsets, is a stack address of
                // unknown offset at the join.
                int? met = mine && theirs && a == b ? a : null;
                if (!mine || a != met)
                {
                    _stackAddresses[name] = met;
                    changed = true;
                }
            }

            changed |= IntersectSlots(_fprSlots, other._fprSlots);
            changed |= IntersectSlots(_addressSlots, other._addressSlots);
            return changed;
        }

        private static bool IntersectSlots(Dictionary<int, int> mine, Dictionary<int, int> theirs)
        {
            var changed = false;
            foreach (var (offset, value) in mine.ToArray())
            {
                if (!theirs.TryGetValue(offset, out var other) || other != value)
                {
                    mine.Remove(offset);
                    changed = true;
                }
            }
            return changed;
        }

        public void Apply(IrInstruction instruction)
        {
            switch (instruction)
            {
                case IrAssign assign:
                    Define(assign.Destination, ValueAddress(assign.Value));
                    break;

                case IrBinary binary:
                    Define(binary.Destination, BinaryAddress(binary));
                    break;

                case IrLoad load:
                {
                    var address = Resolve(load.Address);
                    if (TryNonvolatileFpr(load.Destination, out var fpr))
                    {
                        var restores = load.SizeBytes == 8 && address is { } offset &&
                                       _fprSlots.TryGetValue(offset, out var saved) && saved == fpr;
                        EntryFprs = restores ? EntryFprs | (1u << fpr) : EntryFprs & ~(1u << fpr);
                        break;
                    }

                    // A loaded word is taken not to be a stack address, but for the back chain and other
                    // stack addresses this body stored in its own frame.
                    Define(load.Destination,
                        load.SizeBytes == 4 && address is { } slot && _addressSlots.TryGetValue(slot, out var stored)
                            ? new StackAddress(stored)
                            : null);
                    break;
                }

                case IrStore store:
                {
                    // Through a register that is no stack address, or one of unknown offset (a pointer
                    // walking a local array): taken not to reach the save area (see the summary).
                    if (AddressOf(store.Address.Base) is not { Value: { } baseOffset })
                        break;

                    var offset = checked(baseOffset + store.Address.Offset);
                    KillSlots(offset, store.SizeBytes);
                    if (store.SizeBytes == 8 && TryNonvolatileFpr(store.Source.RegisterName, out var fpr) &&
                        (EntryFprs & (1u << fpr)) != 0)
                    {
                        _fprSlots[offset] = fpr;
                    }
                    else if (store.SizeBytes == 4 && ValueAddress(store.Source) is { Value: { } storedOffset })
                    {
                        _addressSlots[offset] = storedOffset;
                    }
                    break;
                }

                case IrCall call:
                    ApplyCall(call.Target, call.Destination, call.Arguments, isGuestCall: GuestTargetParser.TryParseAddress(call.Target, out _));
                    break;

                case IrIndirectCall call:
                    ApplyCall(null, call.Destination, call.Arguments, isGuestCall: true);
                    break;

                case IrPhi phi:
                    // Architectural registers meet by name at the block entry; a temporary takes the meet
                    // of its sources as they stand here.
                    if (!IrRegisterDataFlow.IsRegisterName(phi.Destination))
                    {
                        var sources = phi.Sources.Values.Select(AddressOf).ToArray();
                        Define(phi.Destination,
                            sources.All(source => source is null) ? null
                            : sources.All(source => source == sources[0]) ? sources[0]
                            : new StackAddress(null));
                    }
                    break;
            }
        }

        private void ApplyCall(string? target, string? destination, IReadOnlyList<IrValue> arguments, bool isGuestCall)
        {
            var stackArgument = arguments.Any(argument => ValueAddress(argument) is not null);
            if (isGuestCall)
            {
                if (target is not null && GuestTargetParser.TryParseAddress(target, out var address) &&
                    TryGetInlineGuestThunkSpec(address, out var spec))
                {
                    ApplyThunk(spec);
                }
                else
                {
                    // The callee saves LR in this frame at r1+4; nothing else of this frame is its to write.
                    if (AddressOf("r1") is { Value: { } r1 })
                        KillSlots(r1 + 4, 4);
                    else
                        KillAllSlots();
                    // r0 and r3-r12 are the callee's; a returned pointer may be one this body passed in.
                    foreach (var volatileGpr in new[] { "r0", "r5", "r6", "r7", "r8", "r9", "r10", "r11", "r12" })
                        _stackAddresses.Remove(volatileGpr);
                    foreach (var returnGpr in new[] { "r3", "r4" })
                    {
                        if (stackArgument) _stackAddresses[returnGpr] = null; else _stackAddresses.Remove(returnGpr);
                    }
                }
            }
            else if (target is not null && target.StartsWith("PPC_PsqSt", StringComparison.Ordinal))
            {
                // psq_st writes at most 8 bytes at its first argument.
                if (arguments.Count > 0 && ValueAddress(arguments[0]) is { Value: { } psqOffset })
                    KillSlots(psqOffset, 8);
            }
            else if (target is not null && target.StartsWith("PPC_PsqL", StringComparison.Ordinal))
            {
                // A load: only its destination below.
            }
            else if (stackArgument)
            {
                // Any other helper given a stack address (dcbz, stwbrx, stfiwx, stwcx.) may write there.
                KillAllSlots();
            }

            if (!string.IsNullOrWhiteSpace(destination))
                Define(destination, null);
        }

        private void ApplyThunk(InlineGuestThunkSpec spec)
        {
            switch (spec.Kind)
            {
                case InlineGuestThunkKind.SaveGpr:
                case InlineGuestThunkKind.SaveFpr:
                {
                    // Stores below r11, 4 or 8 bytes a register from StartRegister to r31/f31.
                    var size = spec.Kind == InlineGuestThunkKind.SaveFpr ? 8 : 4;
                    if (AddressOf("r11") is { Value: { } r11 })
                        KillSlots(r11 + (spec.StartRegister - 32) * size, (32 - spec.StartRegister) * size);
                    else
                        KillAllSlots();
                    break;
                }
                case InlineGuestThunkKind.RestGpr:
                    for (var gpr = spec.StartRegister; gpr <= 31; gpr++)
                        _stackAddresses.Remove($"r{gpr}");
                    break;
                case InlineGuestThunkKind.RestFpr:
                    for (var fpr = Math.Max(14, spec.StartRegister); fpr <= 31; fpr++)
                        EntryFprs &= ~(1u << fpr);
                    break;
            }
        }

        private void Define(string destination, StackAddress? address)
        {
            if (TryNonvolatileFpr(destination, out var fpr))
            {
                EntryFprs &= ~(1u << fpr);
                return;
            }
            var key = Key(destination);
            if (address is { } stackAddress) _stackAddresses[key] = stackAddress.Value; else _stackAddresses.Remove(key);
        }

        private StackAddress? AddressOf(string? name)
        {
            if (string.IsNullOrWhiteSpace(name))
                return null;
            return _stackAddresses.TryGetValue(Key(name), out var offset) ? new StackAddress(offset) : null;
        }

        private StackAddress? ValueAddress(IrValue value) =>
            value.Kind == "register" ? AddressOf(value.RegisterName) : null;

        private int? Resolve(IrAddress address) =>
            AddressOf(address.Base) is { Value: { } offset } ? checked(offset + address.Offset) : null;

        private StackAddress? BinaryAddress(IrBinary binary)
        {
            var left = ValueAddress(binary.Left);
            var right = ValueAddress(binary.Right);
            if (left is null && right is null)
                return null;
            var constant = binary.Right.Kind == "const" ? binary.Right.Constant : null;
            var leftConstant = binary.Left.Kind == "const" ? binary.Left.Constant : null;
            if (left is { Value: { } l } && right is null && constant is { } c &&
                c is >= int.MinValue and <= int.MaxValue)
            {
                if (binary.Op == "add") return new StackAddress(checked(l + (int)c));
                if (binary.Op == "sub") return new StackAddress(checked(l - (int)c));
            }
            if (right is { Value: { } r } && left is null && leftConstant is { } lc && binary.Op == "add" &&
                lc is >= int.MinValue and <= int.MaxValue)
            {
                return new StackAddress(checked(r + (int)lc));
            }
            // Anything else computed from a stack address may still point into this frame.
            return new StackAddress(null);
        }

        private void KillSlots(int offset, int size)
        {
            foreach (var slot in _fprSlots.Keys.Where(slot => slot < offset + size && offset < slot + 8).ToArray())
                _fprSlots.Remove(slot);
            foreach (var slot in _addressSlots.Keys.Where(slot => slot < offset + size && offset < slot + 4).ToArray())
                _addressSlots.Remove(slot);
        }

        private void KillAllSlots()
        {
            _fprSlots.Clear();
            _addressSlots.Clear();
        }

        private static string Key(string name) =>
            IrRegisterDataFlow.IsRegisterName(name) ? IrRegisterDataFlow.BaseName(name) : name;

        private static bool TryNonvolatileFpr(string? name, out int fpr)
        {
            fpr = -1;
            if (string.IsNullOrWhiteSpace(name) || !IrRegisterDataFlow.IsRegisterName(name))
                return false;
            var baseName = IrRegisterDataFlow.BaseName(name);
            return baseName.Length >= 2 && (baseName[0] == 'f' || baseName[0] == 'F') &&
                   int.TryParse(baseName.AsSpan(1), out fpr) && fpr is >= 14 and <= 31;
        }
    }

    /// <summary>A stack address: a known offset from the entry r1, or null for an unknown one.</summary>
    private readonly record struct StackAddress(int? Value);
}

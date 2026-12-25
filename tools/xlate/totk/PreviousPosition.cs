using Ryujinx.Graphics.Shader.IntermediateRepresentation;
using Ryujinx.Graphics.Shader.Translation;
using System.Collections.Generic;
using System.Numerics;

using static Ryujinx.Graphics.Shader.IntermediateRepresentation.OperandHelper;

namespace Ryujinx.Graphics.Shader.Totk
{
    /// <summary>
    /// Makes a vertex shader also write where the vertex was in the last frame, for DLSS and the other upscalers
    /// (runtime/vk_mvprev.c). What moves a vertex between two frames comes from the constant buffers c3 to c16: the camera,
    /// the place of the object, its bones, the clock of wind and water. So everything between those buffers and the
    /// position is computed twice, the second time from the buffers' contents of the last frame, which the runtime binds
    /// 15 slots higher. The program's branches are not doubled: both positions take the way of this frame.
    /// </summary>
    sealed class PreviousPosition
    {
        private const int FirstBank = 3;
        private const int LastBank = 16;
        private const int LastFrame = 15;   // from a bank's slot to that of its last frame

        private readonly BasicBlock[] _blocks;
        private readonly ResourceManager _resources;

        // The operations that the position is made of, and those of them that a bank has a part in.
        private readonly HashSet<INode> _makesPosition = [];
        private readonly HashSet<INode> _fromBanks = [];

        // From this frame to the last: the bindings of the banks, and the values.
        private readonly Dictionary<int, int> _bindings = [];
        private readonly Dictionary<Operand, Operand> _values = [];

        private int _banks;

        private PreviousPosition(BasicBlock[] blocks, ResourceManager resources)
        {
            _blocks = blocks;
            _resources = resources;
        }

        /// <summary>
        /// Adds the output. Location is where it went, or -1: the shader writes no position, no output is free, or no bank
        /// has a part in the position. Banks has bit n for each bank cn that has one; the runtime draws an object whose
        /// banks did not change as standing still.
        /// </summary>
        public static (int Location, int Banks) Add(BasicBlock[] blocks, ResourceManager resources, AttributeUsage attributes)
        {
            int location = 31 - BitOperations.LeadingZeroCount(~(uint)attributes.UsedOutputAttributes);

            if (location < 0)
            {
                return (-1, 0);
            }

            PreviousPosition pass = new(blocks, resources);
            pass.FindWhatMakesThePosition();

            if (pass._banks == 0)
            {
                return (-1, 0);
            }

            pass.FindWhatTheBanksReach();
            pass.ComputeAgain();
            pass.WriteOutput(location);
            attributes.SetOutputUserAttribute(location);

            return (location, pass._banks);
        }

        private void FindWhatMakesThePosition()
        {
            Stack<Operand> values = [];

            foreach (BasicBlock block in _blocks)
            {
                foreach (INode node in block.Operations)
                {
                    if (WritesPosition(node))
                    {
                        values.Push(node.GetSource(2));
                    }
                }
            }

            while (values.TryPop(out Operand value))
            {
                if (value?.Type != OperandType.LocalVariable || value.AsgOp == null || !_makesPosition.Add(value.AsgOp))
                {
                    continue;
                }

                INode node = value.AsgOp;

                if (LoadsBank(node, out int slot))
                {
                    int binding = node.GetSource(0).Value;
                    _banks |= 1 << slot;

                    // Asking for a binding declares the buffer, so only the banks that are read get one.
                    if (!_bindings.ContainsKey(binding))
                    {
                        _bindings.Add(binding, _resources.GetConstantBufferBinding(slot + LastFrame));
                    }
                }

                for (int i = 0; i < node.SourcesCount; i++)
                {
                    Operand source = node.GetSource(i);

                    if (IsBankWord(source))
                    {
                        _banks |= 1 << source.GetCbufSlot();
                    }

                    values.Push(source);
                }
            }
        }

        private void FindWhatTheBanksReach()
        {
            Stack<INode> reached = [];

            foreach (INode node in _makesPosition)
            {
                if (ReadsBank(node))
                {
                    reached.Push(node);
                }
            }

            while (reached.TryPop(out INode node))
            {
                if (!_makesPosition.Contains(node) || !_fromBanks.Add(node))
                {
                    continue;
                }

                for (int i = 0; i < node.DestsCount; i++)
                {
                    if (node.GetDest(i) is { Type: OperandType.LocalVariable } value)
                    {
                        foreach (INode use in value.UseOps)
                        {
                            reached.Push(use);
                        }
                    }
                }
            }
        }

        private void ComputeAgain()
        {
            // The new values first, because around a loop an operation can use one that is made further down.
            foreach (INode node in _fromBanks)
            {
                for (int i = 0; i < node.DestsCount && CanRepeat(node); i++)
                {
                    if (node.GetDest(i) is { Type: OperandType.LocalVariable } value)
                    {
                        _values.Add(value, Local());
                    }
                }
            }

            foreach (BasicBlock block in _blocks)
            {
                for (LinkedListNode<INode> at = block.Operations.First; at != null; at = at.Next)
                {
                    if (_fromBanks.Contains(at.Value) && CanRepeat(at.Value))
                    {
                        at = block.Operations.AddAfter(at, Repeat(at.Value));
                    }
                }
            }
        }

        private void WriteOutput(int location)
        {
            foreach (BasicBlock block in _blocks)
            {
                for (LinkedListNode<INode> at = block.Operations.First; at != null; at = at.Next)
                {
                    if (WritesPosition(at.Value))
                    {
                        Operand component = at.Value.GetSource(1);
                        Operand value = OfLastFrame(at.Value.GetSource(2));

                        at = block.Operations.AddAfter(at, new Operation(Instruction.Store, StorageKind.Output, null,
                            Const((int)IoVariable.UserDefined), Const(location), component, value));
                    }
                }
            }
        }

        /// <summary>The operation with the values, and the banks, of the last frame.</summary>
        private INode Repeat(INode node)
        {
            if (node is PhiNode phi)
            {
                PhiNode again = new(OfLastFrame(phi.Dest));

                for (int i = 0; i < phi.SourcesCount; i++)
                {
                    again.AddSource(phi.GetBlock(i), OfLastFrame(phi.GetSource(i)));
                }

                return again;
            }

            Operation operation = (Operation)node;
            Operand[] results = new Operand[operation.DestsCount];
            Operand[] sources = new Operand[operation.SourcesCount];

            for (int i = 0; i < results.Length; i++)
            {
                results[i] = OfLastFrame(operation.GetDest(i));
            }

            for (int i = 0; i < sources.Length; i++)
            {
                sources[i] = OfLastFrame(operation.GetSource(i));
            }

            if (LoadsBank(operation, out _))
            {
                sources[0] = Const(_bindings[sources[0].Value]);
            }

            Operation copy = operation.StorageKind != StorageKind.None && results.Length == 1
                ? new Operation(operation.Inst, operation.StorageKind, results[0], sources)
                : new Operation(operation.Inst, operation.Index, results, sources);
            copy.ForcePrecise = operation.ForcePrecise;

            return copy;
        }

        private Operand OfLastFrame(Operand value)
        {
            if (value == null)
            {
                return null;
            }

            return IsBankWord(value)
                ? Cbuf(value.GetCbufSlot() + LastFrame, value.GetCbufOffset())
                : _values.GetValueOrDefault(value, value);
        }

        /// <summary>
        /// Texture reads give the same in both frames, near enough, and what changes memory must happen once: their results
        /// of this frame serve for both.
        /// </summary>
        private static bool CanRepeat(INode node)
        {
            return node is PhiNode ||
                   (node.GetType() == typeof(Operation) && node is Operation { Inst: not Instruction.Store } operation &&
                    !Effects.ChangesMemory(operation.Inst));
        }

        private static bool WritesPosition(INode node)
        {
            return node is Operation { Inst: Instruction.Store, StorageKind: StorageKind.Output, SourcesCount: 3 } store &&
                   store.GetSource(0) is { Type: OperandType.Constant, Value: (int)IoVariable.Position };
        }

        private bool ReadsBank(INode node)
        {
            bool reads = LoadsBank(node, out _);

            for (int i = 0; i < node.SourcesCount && !reads; i++)
            {
                reads = IsBankWord(node.GetSource(i));
            }

            return reads;
        }

        /// <summary>A load from a bank at a computed place.</summary>
        private bool LoadsBank(INode node, out int slot)
        {
            slot = -1;

            return node is Operation { Inst: Instruction.Load, StorageKind: StorageKind.ConstantBuffer } load &&
                   load.GetSource(0) is { Type: OperandType.Constant } binding &&
                   _resources.TryGetConstantBufferSlot(binding.Value, out slot) && IsBank(slot);
        }

        /// <summary>A word of a bank at a fixed place, used directly by an operation.</summary>
        private static bool IsBankWord(Operand value)
        {
            return value?.Type == OperandType.ConstantBuffer && IsBank(value.GetCbufSlot());
        }

        private static bool IsBank(int slot) => slot is >= FirstBank and <= LastBank;
    }
}

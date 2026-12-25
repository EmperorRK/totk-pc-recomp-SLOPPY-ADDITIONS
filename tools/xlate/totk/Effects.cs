using Ryujinx.Graphics.Shader.IntermediateRepresentation;
using Ryujinx.Graphics.Shader.StructuredIr;

namespace Ryujinx.Graphics.Shader.Totk
{
    /// <summary>
    /// What the optimizers have to know about an operation before they move, repeat or drop it.
    /// </summary>
    static class Effects
    {
        /// <summary>The operation changes memory, or may, so it runs exactly once and where it stands.</summary>
        public static bool ChangesMemory(Instruction inst)
        {
            return (inst & Instruction.Mask) is
                Instruction.Call or Instruction.ImageAtomic or
                Instruction.AtomicAdd or Instruction.AtomicAnd or Instruction.AtomicOr or Instruction.AtomicXor or
                Instruction.AtomicMinS32 or Instruction.AtomicMinU32 or Instruction.AtomicMaxS32 or Instruction.AtomicMaxU32 or
                Instruction.AtomicSwap or Instruction.AtomicCompareAndSwap;
        }

        /// <summary>
        /// The result depends on which pixels or vertices of the group run at this place in the program. Written out at a
        /// use inside a branch, the same expression sees fewer of them. TotK counts the player's pixels with a sum over the
        /// group; counted inside the branch it was too small, and the camera faded out what stood in front of Link.
        /// </summary>
        private static bool AsksTheGroup(Instruction inst)
        {
            return (inst & Instruction.Mask) is
                Instruction.Ballot or Instruction.VoteAll or Instruction.VoteAllEqual or Instruction.VoteAny or
                Instruction.Shuffle or Instruction.ShuffleDown or Instruction.ShuffleUp or Instruction.ShuffleXor;
        }

        /// <summary>The expression has to stay a statement: nothing may write it out at the places that use its value.</summary>
        public static bool IsBoundToItsPlace(IAstNode expression)
        {
            return expression is AstOperation operation && (ChangesMemory(operation.Inst) || AsksTheGroupAnywhere(operation));
        }

        /// <summary>The value has to stay even when nothing uses it.</summary>
        public static bool ChangesMemory(IAstNode expression)
        {
            return expression is AstOperation operation && ChangesMemory(operation.Inst);
        }

        private static bool AsksTheGroupAnywhere(AstOperation operation)
        {
            bool asks = AsksTheGroup(operation.Inst);

            for (int i = 0; i < operation.SourcesCount && !asks; i++)
            {
                asks = operation.GetSource(i) is AstOperation source && AsksTheGroupAnywhere(source);
            }

            return asks;
        }
    }
}

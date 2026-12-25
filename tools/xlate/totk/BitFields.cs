using Ryujinx.Graphics.Shader.IntermediateRepresentation;
using Ryujinx.Graphics.Shader.Translation;

using static Ryujinx.Graphics.Shader.IntermediateRepresentation.OperandHelper;

namespace Ryujinx.Graphics.Shader.Totk
{
    /// <summary>
    /// Bit fields and shifts whose place is only known when the shader runs. The Switch's chip gives a result for every
    /// place and size; SPIR-V leaves those outside the 32-bit word undefined, and AMD's chips take them modulo 32. The
    /// vertex shaders of the Depths' ground depend on them.
    /// </summary>
    static class BitFields
    {
        /// <summary>
        /// BFE. A field is cut at bit 31. One that starts behind it is 0, or bit 31 repeated when it is signed and not empty.
        /// <paramref name="control"/> holds the position in its first byte and the size in its second.
        /// </summary>
        public static Operand Extract(EmitterContext context, Operand word, Operand control, Operand position, Operand size, bool isSigned)
        {
            if (FitsTheWord(control))
            {
                return Field(word, position, size);
            }

            (Operand start, Operand length) = Cut(context, position, size);
            Operand field = Field(word, start, length);

            if (!isSigned)
            {
                return field;
            }

            Operand sign = context.ConditionalSelect(context.ICompareEqual(size, Const(0)), Const(0), context.ShiftRightS32(word, Const(31)));

            return context.ConditionalSelect(context.ICompareGreaterOrEqualUnsigned(position, Const(32)), sign, field);

            Operand Field(Operand value, Operand first, Operand count)
            {
                return isSigned ? context.BitfieldExtractS32(value, first, count) : context.BitfieldExtractU32(value, first, count);
            }
        }

        /// <summary>BFI. Only the part of the field inside the word is written, which can be nothing.</summary>
        public static Operand Insert(EmitterContext context, Operand word, Operand field, Operand control, Operand position, Operand size)
        {
            if (!FitsTheWord(control))
            {
                (position, size) = Cut(context, position, size);
            }

            return context.BitfieldInsert(word, field, position, size);
        }

        private static bool FitsTheWord(Operand control)
        {
            return control.Type == OperandType.Constant && (control.Value & 0xff) + ((control.Value >> 8) & 0xff) <= 32;
        }

        private static (Operand Position, Operand Size) Cut(EmitterContext context, Operand position, Operand size)
        {
            Operand room = context.ISubtract(Const(32), context.IMinimumU32(position, Const(32)));
            Operand length = context.IMinimumU32(size, room);

            return (context.IMinimumU32(position, Const(31)), length);
        }

        /// <summary>The bits of a shift amount that count, when it is a constant.</summary>
        public static int? ConstantAmount(Operand amount, int mask)
        {
            return amount.Type == OperandType.Constant ? amount.Value & mask : null;
        }

        /// <summary>
        /// SHF, a shift over two words. A shift by 0 would move the other word by 32 places, which is undefined, so it is
        /// the <paramref name="unshifted"/> word instead.
        /// </summary>
        public static Operand UnlessZero(EmitterContext context, int? constant, Operand amount, Operand shifted, Operand unshifted)
        {
            return constant switch
            {
                null => context.ConditionalSelect(context.ICompareEqual(amount, Const(0)), unshifted, shifted),
                0 => unshifted,
                _ => shifted,
            };
        }
    }
}

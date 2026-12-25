using Ryujinx.Graphics.Shader.CodeGen.Spirv;
using Ryujinx.Graphics.Shader.IntermediateRepresentation;
using Ryujinx.Graphics.Shader.StructuredIr;
using Ryujinx.Graphics.Shader.Translation;
using static Spv.Specification;

namespace Ryujinx.Graphics.Shader.Totk
{
    using SpvInstruction = Spv.Generator.Instruction;

    /// <summary>
    /// What we do to the shadow of the sun. TotK draws it from an array of 16-bit depth maps, the cascades, one for each
    /// distance from the camera; its lighting shaders compare a pixel's depth with the map at four points around it. No
    /// other shader of the game compares with an array of maps.
    /// </summary>
    static class SunShadow
    {
        // Eight points in which to look for what throws the shadow, and eight that make up its soft edge, in a unit circle.
        private static readonly (float X, float Y)[] _around =
            [(-0.7f, -0.7f), (0.7f, -0.7f), (-0.7f, 0.7f), (0.7f, 0.7f), (0f, -1f), (0f, 1f), (-1f, 0f), (1f, 0f)];

        private static readonly (float X, float Y)[] _disc =
        [
            (-0.9420f, -0.3991f), (0.9456f, -0.7689f), (-0.0942f, -0.9294f), (0.3450f, 0.2939f),
            (-0.9159f, 0.4577f), (-0.8154f, -0.8791f), (-0.3828f, 0.2768f), (0.9748f, 0.7565f),
        ];

        /// <summary>
        /// The game's chip rounds the depth it compares to the 16 bits of the map. AMD's chips compare the full number, by
        /// which a lit surface can be a hair behind itself and lie in shadow.
        /// </summary>
        public static SpvInstruction RoundToMap(CodeGenContext context, SpvInstruction depth)
        {
            const float Steps = 65535f;

            Number number = new(context, context.TypeFP32(), depth);

            return ((number.Clamp(0f, 1f) * Steps + 0.5f).Floor() * (1f / Steps)).Id;
        }

        /// <summary>One of the four compares: at an explicit level of a 2D array, with nothing else asked for.</summary>
        public static bool IsCompare(bool isArray, int coordinates, ImageOperandsMask operands)
        {
            return isArray && coordinates == 2 && operands == ImageOperandsMask.Lod;
        }

        /// <summary>
        /// Soft shadows (TOTK_PCSS): an edge gets wider with the distance between a thing and its shadow. Eight depths
        /// around the pixel say how far away the things are that shade it, on average; that times pcss.x is the width of
        /// the edge, between pcss.y and pcss.z; eight compares in a disc of that width are the shadow. The sun's rays are
        /// parallel, so a difference of depths is a distance. With pcss.x = 0 the game's own compare runs.
        /// </summary>
        /// <remarks>
        /// All widths are in units of the map, for the second cascade. pcss_depth and pcss_scale have what the numbers have
        /// to be multiplied by for each cascade (runtime/vk_exec_draw.c pcss_cascades), so that a shadow is as wide on the
        /// ground in one as in the next. The narrowest edge is not scaled: it is the map's own resolution.
        /// </remarks>
        public static SpvInstruction SoftCompare(CodeGenContext context, SpvInstruction imageType, SpvInstruction map,
            SpvInstruction place, SpvInstruction depth, SpvInstruction level)
        {
            SpvInstruction f32 = context.TypeFP32(), s32 = context.TypeS32(), truth = context.TypeBool();
            SpvInstruction f32x2 = context.TypeVector(f32, 2), f32x3 = context.TypeVector(f32, 3), f32x4 = context.TypeVector(f32, 4);
            SpvInstruction s32x2 = context.TypeVector(s32, 2), s32x3 = context.TypeVector(s32, 3);

            Number zero = Float(0f), one = Float(1f), pixel = new(context, f32, depth);

            SpvInstruction settings = SupportVector(context, SupportBufferField.Pcss);
            Number width = Part(settings, 0), narrowest = Part(settings, 1), widest = Part(settings, 2), reach = Part(settings, 3);

            SpvInstruction soft = context.Label(), plain = context.Label(), after = context.Label();
            SpvInstruction isSoft = context.FOrdGreaterThan(truth, width.Id, zero.Id);
            context.SelectionMerge(after, SelectionControlMask.MaskNone);
            context.BranchConditional(isSoft, soft, plain);

            context.AddLabel(plain);
            Number plainResult = Compare(place);
            context.Branch(after);

            context.AddLabel(soft);
            SpvInstruction texels = context.Image(imageType, map);
            SpvInstruction size = context.ImageQuerySizeLod(s32x3, texels, Int(0));
            SpvInstruction size2 = context.VectorShuffle(s32x2, size, size, 0, 1);
            SpvInstruction scale = context.ConvertSToF(f32x2, size2);
            SpvInstruction lastTexel = context.ISub(s32x2, size2, context.ConstantComposite(s32x2, Int(1), Int(1)));
            SpvInstruction firstTexel = context.ConstantComposite(s32x2, Int(0), Int(0));
            Number middle = new(context, f32x2, context.VectorShuffle(f32x2, place, place, 0, 1));
            Number cascade = Part(place, 2);
            SpvInstruction cascadeIndex = context.ConvertFToS(s32, cascade.Id);

            SpvInstruction known = context.GlslSClamp(s32, cascadeIndex, Int(0), Int(3));
            Number ofDepth = ForCascade(SupportBufferField.PcssDepth), ofWidth = ForCascade(SupportBufferField.PcssScale);
            ofDepth = OrOne(ofDepth);
            ofWidth = OrOne(ofWidth);
            width *= ofDepth;
            reach *= ofWidth;
            widest = (widest * ofWidth).AtLeast(narrowest);

            // What stands between the pixel and the sun, and how deep it lies on average.
            Number reach2 = Both(reach), sum = zero, found = zero;

            foreach ((float X, float Y) point in _around)
            {
                Number at = middle + Point(point) * reach2;
                SpvInstruction texel = context.ConvertFToS(s32x2, context.FMul(f32x2, at.Id, scale));
                texel = context.GlslSClamp(s32x2, texel, firstTexel, lastTexel);
                texel = context.CompositeConstruct(s32x3, context.CompositeExtract(s32, texel, 0), context.CompositeExtract(s32, texel, 1), cascadeIndex);
                Number stored = Part(context.ImageFetch(f32x4, texels, texel, ImageOperandsMask.Lod, Int(0)), 0);
                SpvInstruction shades = context.FOrdLessThan(truth, stored.Id, pixel.Id);
                sum += Choose(shades, stored, zero);
                found += Choose(shades, one, zero);
            }

            Number average = sum / found.AtLeast(one);
            SpvInstruction anyFound = context.FOrdGreaterThan(truth, found.Id, zero.Id);
            Number radius = Choose(anyFound, (pixel - average) * width, zero).Clamp(narrowest, widest);

            Number radius2 = Both(radius), light = zero;

            foreach ((float X, float Y) point in _disc)
            {
                Number at = middle + Point(point) * radius2;
                light += Compare(context.CompositeConstruct(f32x3, Part(at.Id, 0).Id, Part(at.Id, 1).Id, cascade.Id));
            }

            Number softResult = light * (1f / _disc.Length);
            context.Branch(after);

            context.AddLabel(after);

            return context.Phi(f32, softResult.Id, soft, plainResult.Id, plain);

            Number Float(float value) => new(context, f32, context.Constant(f32, value));
            SpvInstruction Int(int value) => context.Constant(s32, value);
            Number Part(SpvInstruction vector, int index) => new(context, f32, context.CompositeExtract(f32, vector, index));
            Number Both(Number value) => new(context, f32x2, context.CompositeConstruct(f32x2, value.Id, value.Id));
            Number Point((float X, float Y) point) => new(context, f32x2, context.ConstantComposite(f32x2, Float(point.X).Id, Float(point.Y).Id));
            Number Choose(SpvInstruction condition, Number yes, Number no) => new(context, f32, context.Select(f32, condition, yes.Id, no.Id));
            Number Compare(SpvInstruction at) => new(context, f32, context.ImageSampleDrefExplicitLod(f32, map, at, pixel.Id, ImageOperandsMask.Lod, level));
            Number ForCascade(SupportBufferField field) => new(context, f32, context.VectorExtractDynamic(f32, SupportVector(context, field), known));
            Number OrOne(Number value) => Choose(context.FOrdGreaterThan(truth, value.Id, zero.Id), value, one);
        }

        /// <summary>
        /// TOTK_SHADOW_SPREAD: how far the game's four compares lie apart. In the nearest cascade the map is so sharp that an
        /// edge shows four times. The distance is in the first two numbers of vector 56 of the lighting data, whose buffer
        /// is not the same in all shaders. In c4, vector 56 belongs to the matrices of the cascades.
        /// </summary>
        public static OperationResult Spread(CodeGenContext context, AstOperation load, OperationResult loaded)
        {
            if (loaded.Type != AggregateType.FP32 || !IsDistance(context, load) || !UsesCascades(context))
            {
                return loaded;
            }

            SpvInstruction f32 = context.TypeFP32();
            SpvInstruction factor = context.CompositeExtract(f32, SupportVector(context, SupportBufferField.ShadowSpread), 0);

            return new OperationResult(AggregateType.FP32, context.FMul(f32, loaded.Value, factor));
        }

        private static bool IsDistance(CodeGenContext context, AstOperation load)
        {
            return context.Definitions.Stage == ShaderStage.Fragment &&
                   load is { StorageKind: StorageKind.ConstantBuffer, SourcesCount: 4 } &&
                   load.GetSource(0) is AstOperand { Type: OperandType.Constant } buffer &&
                   load.GetSource(1) is AstOperand { Type: OperandType.Constant, Value: 0 } &&
                   load.GetSource(2) is AstOperand { Type: OperandType.Constant, Value: 56 } &&
                   load.GetSource(3) is AstOperand { Type: OperandType.Constant, Value: 0 or 1 } &&
                   context.Properties.ConstantBuffers.TryGetValue(buffer.Value, out BufferDefinition definition) &&
                   definition.Name != "fp_c4";
        }

        private static bool UsesCascades(CodeGenContext context)
        {
            const SamplerType Kind = SamplerType.Mask | SamplerType.Array | SamplerType.Shadow;

            foreach (TextureDefinition texture in context.Properties.Textures.Values)
            {
                if ((texture.Type & Kind) == (SamplerType.Texture2D | SamplerType.Array | SamplerType.Shadow))
                {
                    return true;
                }
            }

            return false;
        }

        private static SpvInstruction SupportVector(CodeGenContext context, SupportBufferField field)
        {
            SpvInstruction vector = context.TypeVector(context.TypeFP32(), 4);
            SpvInstruction pointer = context.AccessChain(context.TypePointer(StorageClass.Uniform, vector),
                context.ConstantBuffers[SupportBuffer.Binding], context.Constant(context.TypeS32(), (int)field));

            return context.Load(vector, pointer);
        }

        /// <summary>A floating-point number or vector of the shader, so that arithmetic on it reads as such.</summary>
        private readonly struct Number(CodeGenContext context, SpvInstruction type, SpvInstruction id)
        {
            private readonly CodeGenContext _context = context;
            private readonly SpvInstruction _type = type;

            public SpvInstruction Id { get; } = id;

            private Number With(SpvInstruction result) => new(_context, _type, result);
            private SpvInstruction Constant(float value) => _context.Constant(_type, value);

            public static Number operator +(Number a, Number b) => a.With(a._context.FAdd(a._type, a.Id, b.Id));
            public static Number operator +(Number a, float b) => a.With(a._context.FAdd(a._type, a.Id, a.Constant(b)));
            public static Number operator -(Number a, Number b) => a.With(a._context.FSub(a._type, a.Id, b.Id));
            public static Number operator *(Number a, Number b) => a.With(a._context.FMul(a._type, a.Id, b.Id));
            public static Number operator *(Number a, float b) => a.With(a._context.FMul(a._type, a.Id, a.Constant(b)));
            public static Number operator /(Number a, Number b) => a.With(a._context.FDiv(a._type, a.Id, b.Id));

            public Number AtLeast(Number least) => With(_context.GlslFMax(_type, Id, least.Id));
            public Number Clamp(Number least, Number most) => With(_context.GlslFClamp(_type, Id, least.Id, most.Id));
            public Number Clamp(float least, float most) => With(_context.GlslFClamp(_type, Id, Constant(least), Constant(most)));
            public Number Floor() => With(_context.GlslFloor(_type, Id));
        }
    }
}

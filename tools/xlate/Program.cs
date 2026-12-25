// totk_xlate: turns a shader of the game, Maxwell code, into SPIR-V for Vulkan with Ryujinx's shader translator.
//
//     totk_xlate --serve               one request a line, one answer a line, until the input ends
//     totk_xlate <jobs.json> <folder>  a JSON array of jobs; the exit code is 1 when one of them failed
//
// A request is {"job": {...}, "out": "<folder>"}, its answer "ok <key>" or "fail <key> <why>", with "?" for the key when
// the line made no sense. The output carries nothing else. runtime/gfx_shader.c build_request writes the jobs:
//
//     key, stage          name of the files that come out; "vs", "ps" or "cs"
//     code                file with the program, for "vs" and "ps" behind its header of 0x50 bytes
//     c1                  hex, the program's own constants: the targets of its computed jumps are there
//     tex, img            {"slot": kind of texture}, {"slot": {"type": kind, "fmt": format}}
//     attr, fout          {"location": "float", "sint" or "uint"} of vertex inputs and colour outputs
//     local, shared       size of a compute group, and bytes of memory it shares
//     early_fragment_tests  the depth test comes before the shader
//     debug               true unless it says false: leave the program unoptimized, to read it
//     mvprev              also write the position of the last frame (Totk/PreviousPosition.cs)
//   What the graphics card needs, where it is not the usual (runtime/vk_caps.c):
//     reduced             only positions have to be exact
//     softfloat64         no 64-bit floats, use 32 bits
//     sbuf_align          storage buffers are bound at multiples of this
//     subgroup            invocations in a group, if not 32
//     gather_bias         bits below a texel that a gather still sees
//     zero_locals         variables start at 0
//
// The answers are <key>.spv and <key>.res.json, which says what is bound where.
using Ryujinx.Common.Memory;
using Ryujinx.Graphics.Shader;
using Ryujinx.Graphics.Shader.Translation;
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Text.Json.Nodes;

if (args is ["--serve"])
{
    while (Console.ReadLine() is string line)
    {
        if (line.Length != 0)
        {
            Console.WriteLine(Serve(line));
            Console.Out.Flush();
        }
    }

    return 0;
}

if (args is not [string list, string folder])
{
    Console.Error.WriteLine("usage: totk_xlate --serve | totk_xlate <jobs.json> <folder>");
    return 2;
}

int failed = 0;
JsonArray jobs = JsonNode.Parse(File.ReadAllText(list)).AsArray();

foreach (JsonNode job in jobs)
{
    if (Try(() => Job.Run(job.AsObject(), folder)) is string why)
    {
        failed++;
        Console.Error.WriteLine($"{(string)job["key"]}: {why}");
    }
}

Console.WriteLine($"{jobs.Count - failed} translated, {failed} failed");
return failed == 0 ? 0 : 1;

static string Serve(string line)
{
    string key = "?";
    string why = Try(() =>
    {
        JsonObject request = JsonNode.Parse(line).AsObject();
        JsonObject job = request["job"].AsObject();
        key = (string)job["key"];
        Job.Run(job, (string)request["out"]);
    });

    return why == null ? $"ok {key}" : $"fail {key} {why}";
}

// What went wrong, on one line, or null.
static string Try(Action action)
{
    try
    {
        action();
        return null;
    }
    catch (Exception e)
    {
        if (Environment.GetEnvironmentVariable("TOTK_XLATE_STACK") != null)
        {
            Console.Error.WriteLine(e.StackTrace);
        }

        return $"{e.GetType().Name}: {e.Message.Split('\n')[0].TrimEnd()}";
    }
}

static class Job
{
    private static readonly JsonSerializerOptions _indented = new() { WriteIndented = true };

    public static void Run(JsonObject job, string folder)
    {
        string path = Path.Combine(folder, (string)job["key"]);
        Host host = new(job);

        TranslationFlags flags = host.Is("debug", otherwise: true) ? TranslationFlags.DebugMode : 0;

        if ((string)job["stage"] == "cs")
        {
            flags |= TranslationFlags.Compute;
        }

        ShaderProgram program = Translator
            .CreateContext(0, host, new TranslationOptions(TargetLanguage.Spirv, TargetApi.Vulkan, flags))
            .Translate();

        Directory.CreateDirectory(folder);
        File.WriteAllBytes(path + ".spv", program.BinaryCode);
        File.WriteAllText(path + ".res.json", Describe(job, host, program.Info).ToJsonString(_indented));
    }

    // The runtime reads this with a small scanner of its own (gfx_shader.c json_int), which knows these names.
    private static JsonObject Describe(JsonObject job, Host host, ShaderProgramInfo info)
    {
        JsonObject answer = new()
        {
            ["key"] = (string)job["key"],
            ["stage"] = (string)job["stage"],
            ["notes"] = List(host.Notes, note => note),
            ["cbufs"] = List(info.CBuffers, b => new JsonObject { ["binding"] = b.Binding, ["slot"] = b.Slot }),
            ["sbufs"] = List(info.SBuffers, b => new JsonObject
            {
                ["binding"] = b.Binding,
                ["slot"] = b.Slot,
                ["cb_slot"] = b.SbCbSlot,
                ["cb_offset"] = b.SbCbOffset,
                ["flags"] = (int)b.Flags,
            }),
            ["textures"] = List(info.Textures, Texture),
            ["images"] = List(info.Images, Texture),
            ["uses_frag_coord"] = info.UsesFragCoord,
            ["frag_out_map"] = info.FragmentOutputMap,
            ["tex_queried"] = List(host.TextureSlots, slot => slot),
            ["img_queried"] = List(host.ImageSlots, slot => slot),
        };

        if (host.QueryPreviousPosition())
        {
            answer["mvprev"] = host.PreviousPosition.Location;
            answer["mvprev_banks"] = host.PreviousPosition.Banks;
        }

        return answer;
    }

    private static JsonNode Texture(TextureDescriptor t) => new JsonObject
    {
        ["binding"] = t.Binding,
        ["type"] = (int)t.Type,
        ["format"] = t.Format.ToString(),
        ["cbuf_slot"] = t.CbufSlot,
        ["handle"] = t.HandleIndex,
        ["array"] = t.ArrayLength,
        ["separate"] = t.Separate,
        ["flags"] = (int)t.Flags,
    };

    private static JsonArray List<T>(IEnumerable<T> items, Func<T, JsonNode> describe) => new(items.Select(describe).ToArray());
}

// The translator's questions about the program, the game's state and the graphics card, answered from the job.
sealed class Host : IGpuAccessor
{
    // The game's textures are found through constant buffer 2: from here on, 8 bytes for the texture of each slot.
    private const int HandleBuffer = 2;
    private const int FirstHandle = 0x168;
    private const int EndOfHandles = 0x568;
    private const int HandleSize = 8;

    private readonly JsonObject _job;
    private readonly byte[] _code;
    private readonly byte[] _constants;
    private int _nextBinding = SupportBuffer.Binding + 1;

    public List<string> Notes { get; } = [];
    public SortedSet<int> TextureSlots { get; } = [];
    public SortedSet<int> ImageSlots { get; } = [];
    public (int Location, int Banks) PreviousPosition { get; private set; } = (-1, 0);

    public Host(JsonObject job)
    {
        _job = job;
        _code = File.ReadAllBytes((string)job["code"]);
        _constants = Convert.FromHexString((string)job["c1"] ?? "");
    }

    public bool Is(string name, bool otherwise = false)
    {
        return _job[name] is JsonValue value && value.TryGetValue(out bool answer) ? answer : otherwise;
    }

    private int Number(string name, int otherwise) => (int?)_job[name] ?? otherwise;

    // ---- the program

    public ReadOnlySpan<ulong> GetCode(ulong address, int minimumSize)
    {
        return MemoryMarshal.Cast<byte, ulong>(_code.AsSpan((int)address));
    }

    public uint ConstantBuffer1Read(int offset)
    {
        if (offset >= 0 && offset + sizeof(uint) <= _constants.Length)
        {
            return BitConverter.ToUInt32(_constants, offset);
        }

        Notes.Add($"no constant at {offset:x}: there are {_constants.Length} bytes");
        return 0;
    }

    // ---- where things are bound: all in set 0, numbered as they come

    private SetBindingPair Bind(int count)
    {
        int binding = _nextBinding;
        _nextBinding += count;

        return new SetBindingPair(0, binding);
    }

    public SetBindingPair CreateConstantBufferBinding(int index) => Bind(1);
    public SetBindingPair CreateStorageBufferBinding(int index) => Bind(1);
    public SetBindingPair CreateTextureBinding(int count, bool isBuffer) => Bind(count);
    public SetBindingPair CreateImageBinding(int count, bool isBuffer) => Bind(count);

    // ---- textures

    public int QuerySamplerArrayLengthFromPool() => 32;
    public int QueryTextureArrayLengthFromPool() => 32;
    public int QueryTextureArrayLengthFromBuffer(int slot) => 32;

    public SamplerType QuerySamplerType(int handle, int cbufSlot = -1)
    {
        string kind = null;

        if (Slot(handle, cbufSlot) is int slot)
        {
            TextureSlots.Add(slot);
            kind = (string)_job["tex"]?[$"{slot}"] ?? (string)_job["img"]?[$"{slot}"]?["type"];
        }

        if (kind == null)
        {
            Notes.Add($"texture {handle:x} of buffer {cbufSlot} is not in the job: taken as 2d");
        }

        // A depth texture is read like any other; only its view differs, which the runtime makes.
        return (kind ?? "").Replace("_depth", "") switch
        {
            "1d" => SamplerType.Texture1D,
            "1darray" => SamplerType.Texture1D | SamplerType.Array,
            "2darray" => SamplerType.Texture2D | SamplerType.Array,
            "2dms" => SamplerType.Texture2D | SamplerType.Multisample,
            "2dmsarray" => SamplerType.Texture2D | SamplerType.Multisample | SamplerType.Array,
            "3d" => SamplerType.Texture3D,
            "cube" => SamplerType.TextureCube,
            "cubearray" => SamplerType.TextureCube | SamplerType.Array,
            "buffer" => SamplerType.TextureBuffer,
            _ => SamplerType.Texture2D,
        };
    }

    public TextureFormat QueryTextureFormat(int handle, int cbufSlot = -1)
    {
        string name = null;

        if (Slot(handle, cbufSlot) is int slot)
        {
            ImageSlots.Add(slot);
            name = (string)_job["img"]?[$"{slot}"]?["fmt"];
        }

        if (name == null)
        {
            Notes.Add($"image {handle:x} of buffer {cbufSlot} is not in the job: taken as R8G8B8A8Unorm");
        }

        return Enum.TryParse(name, ignoreCase: true, out TextureFormat format) ? format : TextureFormat.R8G8B8A8Unorm;
    }

    private static int? Slot(int handle, int buffer)
    {
        (int word, _, _) = TextureHandle.UnpackOffsets(handle);
        int offset = word * sizeof(int);
        bool isHandle = offset is >= FirstHandle and < EndOfHandles && (offset - FirstHandle) % HandleSize == 0;

        return isHandle && (buffer < 0 || (buffer & 0xffff) == HandleBuffer) ? (offset - FirstHandle) / HandleSize : null;
    }

    // ---- the game's state

    public GpuGraphicsState QueryGraphicsState()
    {
        Array32<AttributeType> inputs = default;
        Array8<AttributeType> outputs = default;

        foreach ((int location, AttributeType type) in Types("attr"))
        {
            inputs[location] = type;
        }

        foreach ((int location, AttributeType type) in Types("fout"))
        {
            outputs[location] = type;
        }

        return new GpuGraphicsState(
            earlyZForce: Is("early_fragment_tests"),
            topology: InputTopology.Triangles,
            tessCw: false,
            tessPatchType: TessPatchType.Triangles,
            tessSpacing: TessSpacing.EqualSpacing,
            alphaToCoverageEnable: false,
            alphaToCoverageDitherEnable: false,
            viewportTransformDisable: false,
            depthMode: false,   // the depth range is the pipeline's affair (VK_EXT_depth_clip_control)
            programPointSizeEnable: false,
            pointSize: 1f,
            alphaTestCompare: AlphaTestOp.Always,
            alphaTestReference: 0f,
            attributeTypes: in inputs,
            hasConstantBufferDrawParameters: false,
            fragmentOutputTypes: in outputs,
            dualSourceBlendEnable: false,
            yNegateEnabled: false,
            originUpperLeft: true,
            halvePrimitiveId: false);
    }

    private IEnumerable<(int, AttributeType)> Types(string name)
    {
        return (_job[name]?.AsObject() ?? []).Select(entry => (int.Parse(entry.Key), (string)entry.Value switch
        {
            "sint" => AttributeType.Sint,
            "uint" => AttributeType.Uint,
            _ => AttributeType.Float,
        }));
    }

    private int GroupSize(int axis) => _job["local"] is JsonArray size && axis < size.Count ? (int)size[axis] : 1;

    public int QueryComputeLocalSizeX() => GroupSize(0);
    public int QueryComputeLocalSizeY() => GroupSize(1);
    public int QueryComputeLocalSizeZ() => GroupSize(2);
    public int QueryComputeSharedMemorySize() => Number("shared", 0);

    // ---- the graphics card

    public bool QueryHostSupportsDepthClipControl() => true;
    public bool QueryHostSupportsTextureShadowLod() => true;

    // Vulkan wants the offsets of a texture read to be constants. The translator then works around those that are not.
    public bool QueryHostSupportsNonConstantTextureOffset() => false;

    public bool QueryHostSupportsShaderFloat64() => !Is("softfloat64");
    public bool QueryHostReducedPrecision() => Is("reduced");
    public int QueryHostGatherBiasPrecision() => Number("gather_bias", 0);
    public int QueryHostSubgroupSize() => Number("subgroup", 32);
    public bool QueryHasUnalignedStorageBuffer() => _job.ContainsKey("sbuf_align");
    public int QueryHostStorageBufferOffsetAlignment() => Number("sbuf_align", 16);
    public bool QueryZeroLocals() => Is("zero_locals");

    public bool QueryPreviousPosition() => Is("mvprev");
    public void ReportPreviousPosition(int location, int banks) => PreviousPosition = (location, banks);
}

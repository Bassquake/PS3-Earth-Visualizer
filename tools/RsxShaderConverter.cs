// Converts compiled PS3 RSX Cg shaders (.vpo / .fpo) to an assembly listing, GLSL 4.50 and HLSL for SDL_GPU.
//
// The instruction encoding and semantics are ported from RPCS3 (https://github.com/RPCS3/rpcs3,
// commit 127867be, rpcs3/Emu/RSX/Program), which is licensed GPL-2.0. This file is a derived work
// under the same licence. That covers this tool, not the shaders it reads.
//
// Written for C# 5 so that Windows' built-in compiler can build it (see convert_shaders.ps1).

using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;

public class ConvertedShader
{
    public bool IsFragment;
    public string Glsl;
    public string Hlsl;
    public string Layout;   // samplers and uniform offsets of the HLSL version
    public string Asm;
    public int Instructions;
    public List<string> Warnings = new List<string>();
}

public static class RsxShaderConverter
{
    public static ConvertedShader Convert(byte[] data, string name)
    {
        CgBinary cg = new CgBinary(data);
        ConvertedShader glsl = Run(cg, name, false), hlsl = Run(cg, name, true);
        glsl.Hlsl = hlsl.Glsl;
        glsl.Layout = hlsl.Layout;
        return glsl;
    }

    static ConvertedShader Run(CgBinary cg, string name, bool hlsl)
    {
        return cg.IsFragment ? new FragmentConverter(cg, name, hlsl).Run() : new VertexConverter(cg, name, hlsl).Run();
    }
}

class CgParam
{
    public string Name, Semantic;
    public uint Type, Resource, Variability, Direction;
    public int ResourceIndex;
    public bool Referenced;
    public float[] Default;
    public List<int> Embedded = new List<int>();   // byte offsets of this parameter's constants in the microcode

    public bool IsOutput { get { return Direction == 4098; } }
    public bool IsVarying { get { return Variability == 4101; } }
    public bool IsLiteral { get { return Variability == 4103; } }
    public bool IsSampler { get { return Type >= 1065 && Type <= 1069; } }

    public int Size
    {
        get
        {
            if (Type >= 1045 && Type <= 1048) return (int)Type - 1044;
            if (Type == 1091) return 1;
            return 4;
        }
    }

    public string TypeName
    {
        get
        {
            if (Type == 1045 || Type == 1091) return "float";
            if (Type >= 1046 && Type <= 1048) return "float" + (Type - 1044);
            if (Type >= 1049 && Type <= 1064) return "float" + ((Type - 1049) / 4 + 1) + "x" + ((Type - 1049) % 4 + 1);
            switch (Type)
            {
                case 1065: return "sampler1D";
                case 1066: return "sampler2D";
                case 1067: return "sampler3D";
                case 1068: return "samplerRECT";
                case 1069: return "samplerCUBE";
            }
            return "type" + Type;
        }
    }
}

class CgBinary
{
    public readonly byte[] Data;
    public readonly bool IsFragment;
    public readonly int Program, Ucode, UcodeSize;
    public readonly List<CgParam> Params = new List<CgParam>();

    public CgBinary(byte[] data)
    {
        Data = data;
        uint profile = U32(0);
        if (profile != 7003 && profile != 7004) throw new InvalidDataException("not an RSX Cg binary (profile " + profile + ")");
        IsFragment = profile == 7004;
        int count = (int)U32(12), table = (int)U32(16);
        Program = (int)U32(20);
        UcodeSize = (int)U32(24);
        Ucode = (int)U32(28);

        for (int i = 0; i < count; i++)
        {
            int p = table + i * 48;
            CgParam c = new CgParam();
            c.Type = U32(p);
            c.Resource = U32(p + 4);
            c.Variability = U32(p + 8);
            c.ResourceIndex = (int)U32(p + 12);
            c.Name = Str((int)U32(p + 16));
            int def = (int)U32(p + 20), emb = (int)U32(p + 24);
            c.Semantic = Str((int)U32(p + 28));
            c.Direction = U32(p + 32);
            c.Referenced = U32(p + 40) != 0;
            if (def != 0) c.Default = Enumerable.Range(0, 4).Select(n => F32(U32(def + n * 4))).ToArray();
            if (emb != 0)
                for (int n = (int)U32(emb), k = 1; k <= n; k++) c.Embedded.Add((int)U32(emb + k * 4));
            Params.Add(c);
        }
    }

    public uint U32(int p) { return (uint)(Data[p] << 24 | Data[p + 1] << 16 | Data[p + 2] << 8 | Data[p + 3]); }

    // Fragment microcode words have their 16-bit halves swapped.
    public uint U32Swapped(int p) { uint v = U32(p); return v << 16 | v >> 16; }

    public static float F32(uint v) { return BitConverter.ToSingle(BitConverter.GetBytes(v), 0); }

    string Str(int p)
    {
        if (p == 0) return "";
        int end = Array.IndexOf(Data, (byte)0, p);
        return Encoding.ASCII.GetString(Data, p, end - p);
    }
}

// Things shared by both stages: naming, uniform declarations, operand formatting, masked assignment.
abstract class Converter
{
    protected const string XYZW = "xyzw";
    protected readonly bool hlsl;
    protected readonly CgBinary cg;
    protected readonly string shaderName;
    protected readonly ConvertedShader result = new ConvertedShader();
    protected readonly StringBuilder body = new StringBuilder();
    protected readonly StringBuilder asm = new StringBuilder();
    protected readonly SortedSet<string> temps = new SortedSet<string>(StringComparer.Ordinal);
    protected readonly HashSet<CgParam> used = new HashSet<CgParam>();
    readonly Dictionary<CgParam, string> names = new Dictionary<CgParam, string>();
    readonly HashSet<string> taken = new HashSet<string>();

    static readonly HashSet<string> Reserved = new HashSet<string>((
        "input output sampler texture sample smooth flat centroid noperspective patch common partition active filter " +
        "image shared buffer uniform in out inout varying attribute const layout precise invariant half fixed float " +
        "vec2 vec3 vec4 mat2 mat3 mat4 int uint bool main discard return if else for while do switch case default " +
        "matrix vector point line triangle linear pass string register lerp frac select ddx ddy rsqrt saturate " +
        "abs min max mix dot fract floor sin cos exp2 log2 normalize clamp cross length pow sqrt step").Split(' '));

    protected Converter(CgBinary cg, string name, bool hlsl)
    {
        this.cg = cg;
        this.hlsl = hlsl;
        shaderName = name;
        result.IsFragment = cg.IsFragment;
        taken.Add("fp");
        taken.Add("vp");
        foreach (string s in "position fragCoord depth".Split(' ')) taken.Add(s);
    }

    protected static bool Bit(uint w, int b) { return (w >> b & 1) != 0; }
    protected static int Bits(uint w, int b, int n) { return (int)(w >> b & ((1u << n) - 1)); }
    protected static Exception Unsupported(string what) { return new NotSupportedException("unsupported: " + what); }

    protected void Line(string s) { body.Append("    ").Append(s).Append('\n'); }

    // ---- names ----

    protected static readonly Regex ArrayName = new Regex(@"^(.*)\[(\d+)\]$");

    protected string NameOf(CgParam p)
    {
        string n;
        if (names.TryGetValue(p, out n)) return n;
        Match m = ArrayName.Match(p.Name);
        n = m.Success ? ArrayBase(m.Groups[1].Value) + "[" + m.Groups[2].Value + "]" : Unique(Clean(p.Name));
        names[p] = n;
        return n;
    }

    readonly Dictionary<string, string> arrayBases = new Dictionary<string, string>();

    protected string ArrayBase(string raw)
    {
        string n;
        if (!arrayBases.TryGetValue(raw, out n)) arrayBases[raw] = n = Unique(Clean(raw));
        return n;
    }

    static string Clean(string s)
    {
        s = Regex.Replace(s, @"[^A-Za-z0-9_]", "_");
        s = Regex.Replace(s, "__+", "_");
        if (Reserved.Contains(s) || s.StartsWith("gl_") || Regex.IsMatch(s, @"^(r|h|cc|s)\d+$") || char.IsDigit(s[0])) s = "p_" + s;
        return s;
    }

    string Unique(string s)
    {
        string n = s;
        for (int i = 2; !taken.Add(n); i++) n = s + "_" + i;
        return n;
    }

    // ---- literals and swizzles ----

    protected string Lit(float f)
    {
        if (float.IsNaN(f) || float.IsInfinity(f))
            return "uintBitsToFloat(0x" + BitConverter.ToUInt32(BitConverter.GetBytes(f), 0).ToString("x8") + "u)";
        string s = f.ToString("R", CultureInfo.InvariantCulture);
        return s.IndexOfAny(new[] { '.', 'E' }) < 0 ? s + ".0" : s;
    }

    protected string Vec(int n) { return n == 1 ? "float" : (hlsl ? "float" : "vec") + n; }

    protected string Join(IList<string> parts)
    {
        if (parts.Count == 1) return parts[0];
        return parts.All(p => p == parts[0]) ? Splat(parts[0], parts.Count) : Vec(parts.Count) + "(" + string.Join(", ", parts) + ")";
    }

    protected string Splat(string scalar, int n) { return n == 1 ? scalar : hlsl ? "(" + scalar + ")." + new string('x', n) : Vec(n) + "(" + scalar + ")"; }

    protected static string Swz(IEnumerable<int> lanes) { return "." + string.Concat(lanes.Select(l => XYZW[l])); }

    // Selects components of a vec4-valued expression.
    protected static string Pick(string expr, IList<int> lanes)
    {
        return lanes.SequenceEqual(new[] { 0, 1, 2, 3 }) ? expr : expr + Swz(lanes);
    }

    // Selects components of a uniform that may be narrower than four; missing ones come from fill.
    protected string PickUniform(string name, int size, float[] fill, IList<int> comps)
    {
        if (comps.All(c => c < size))
        {
            // In HLSL every uniform is declared as a float4.
            if (size == 1) return hlsl ? name + Swz(comps) : Splat(name, comps.Count);
            return comps.SequenceEqual(Enumerable.Range(0, size)) && (size == 4 || !hlsl) ? name : name + Swz(comps);
        }
        return Join(comps.Select(c => c < size ? (size == 1 && !hlsl ? name : name + "." + XYZW[c]) : Lit(fill[c])).ToList());
    }

    protected string Literal(float[] v, IList<int> comps, bool abs, bool neg)
    {
        return Join(comps.Select(c =>
        {
            float f = abs ? Math.Abs(v[c]) : v[c];
            return Lit(neg ? -f : f);
        }).ToList());
    }

    protected static string Add(string a, string b) { return b.StartsWith("-") ? a + " - " + b.Substring(1) : a + " + " + b; }

    protected string Compare(string op, string a, string b, int n)
    {
        if (n == 1 || hlsl) return a + " " + op + " " + b;
        string f = op == "<" ? "lessThan" : op == "<=" ? "lessThanEqual" : op == ">" ? "greaterThan" :
                   op == ">=" ? "greaterThanEqual" : op == "==" ? "equal" : "notEqual";
        return f + "(" + a + ", " + b + ")";
    }

    protected string SetOn(string op, string a, string b, int n)
    {
        return n == 1 ? "(" + a + " " + op + " " + b + ") ? 1.0 : 0.0" : (hlsl ? "(" + Vec(n) + ")" : Vec(n)) + "(" + Compare(op, a, b, n) + ")";
    }

    // Condition codes: 3 bits, lt=1 eq=2 gt=4.
    protected static readonly string[] CondOps = { null, "<", "==", "<=", ">", "!=", ">=", null };
    protected static readonly string[] CondNames = { "FL", "LT", "EQ", "LE", "GT", "NE", "GE", "TR" };

    // target.lanes = value, optionally only where cc[swizzle[lane]] <op> 0.
    protected void Assign(string target, IList<int> lanes, string value, int cond, string cc, int[] ccSwizzle)
    {
        string dst = Pick(target, lanes);
        if (cond == 7) { Line(dst + " = " + value + ";"); return; }
        List<int> cl = lanes.Select(l => ccSwizzle[l]).ToList();
        temps.Add(cc);
        if (lanes.Count == 1 || cl.All(c => c == cl[0]))
            Line("if (" + cc + "." + XYZW[cl[0]] + " " + CondOps[cond] + " 0.0) " + dst + " = " + value + ";");
        else
        {
            string test = Compare(CondOps[cond], Pick(cc, cl), Splat("0.0", cl.Count), cl.Count);
            Line(dst + " = " + (hlsl ? "select(" + test + ", " + value + ", " + dst : "mix(" + dst + ", " + value + ", " + test) + ");");
        }
    }

    // ---- output ----

    protected string Header(string stage)
    {
        return (hlsl ? "" : "#version 450\n") + "// Converted from " + shaderName + " (RSX " + stage + " program, " + result.Instructions + " instructions)\n";
    }

    protected string TempDeclarations()
    {
        StringBuilder sb = new StringBuilder();
        foreach (string t in temps.OrderBy(t => t.TrimEnd("0123456789".ToCharArray()), StringComparer.Ordinal)
                                  .ThenBy(t => int.Parse(Regex.Match(t, @"\d+$").Value)))
            sb.Append(hlsl ? "    float4 " + t + " = 0.0;\n" : "    vec4 " + t + " = vec4(0.0);\n");
        return sb.ToString();
    }

    // Plain uniforms go in one std140 block, which both OpenGL and Vulkan accept. The instance name keeps
    // same-named uniforms in the two stages from clashing when OpenGL links them.
    protected string UniformBlock(string blockName, int binding, Func<CgParam, string> note)
    {
        StringBuilder sb = new StringBuilder();
        HashSet<string> done = new HashSet<string>();
        foreach (CgParam p in cg.Params.Where(p => used.Contains(p) && !p.IsVarying && !p.IsSampler && !p.IsLiteral))
        {
            string n = NameOf(p);
            Match m = ArrayName.Match(p.Name);
            if (m.Success)
            {
                string raw = m.Groups[1].Value;
                if (!done.Add(raw)) continue;
                List<CgParam> items = cg.Params.Where(q => ArrayName.Match(q.Name).Groups[1].Value == raw).ToList();
                int count = items.Max(q => int.Parse(ArrayName.Match(q.Name).Groups[2].Value)) + 1;
                CgParam whole = cg.Params.FirstOrDefault(q => q.Name == raw);
                bool matrix = whole != null && whole.Type >= 1049 && whole.Type <= 1064;
                sb.Append("    " + Vec(p.Size) + " " + ArrayBase(raw) + "[" + count + "];" +
                          (matrix ? " // Cg " + whole.TypeName + ", one element per row" : "") + "\n");
            }
            else sb.Append("    " + Vec(p.Size) + " " + n + ";" + note(p) + "\n");
        }
        if (sb.Length == 0) return "";
        return "layout(std140, binding = " + binding + ") uniform " + blockName + "\n{\n" + sb + "} " + (cg.IsFragment ? "fp" : "vp") + ";\n\n";
    }

    // HLSL names for the few functions and built-ins that differ.
    protected static string ToHlsl(string code)
    {
        if (code.Contains("Half2x16")) throw Unsupported("H/R register overlap in HLSL");
        code = code.Replace("* gl_FragCoord.w", "/ fragCoord.w").Replace("gl_FragCoord", "fragCoord");
        code = code.Replace("gl_Position", "position").Replace("gl_FragDepth", "depth");
        code = Regex.Replace(code, @"\bfract\(", "frac(");
        code = Regex.Replace(code, @"\bmix\(", "lerp(");
        code = Regex.Replace(code, @"\binversesqrt\(", "rsqrt(");
        code = Regex.Replace(code, @"\bdFd([xy])\(", "dd$1(");
        return Regex.Replace(code, @"\buintBitsToFloat\(", "asfloat(");
    }

    // One float4 per element, which has the same layout in Direct3D and Vulkan.
    protected string HlslUniforms(int space, StringBuilder layout)
    {
        StringBuilder sb = new StringBuilder();
        HashSet<string> done = new HashSet<string>();
        int slot = 0;
        foreach (CgParam p in cg.Params.Where(p => used.Contains(p) && !p.IsVarying && !p.IsSampler && !p.IsLiteral))
        {
            string n = NameOf(p);
            int count = 1;
            Match m = ArrayName.Match(p.Name);
            if (m.Success)
            {
                string raw = m.Groups[1].Value;
                if (!done.Add(raw)) continue;
                count = cg.Params.Where(q => ArrayName.Match(q.Name).Groups[1].Value == raw)
                                 .Max(q => int.Parse(ArrayName.Match(q.Name).Groups[2].Value)) + 1;
                n = ArrayBase(raw);
            }
            sb.Append("    float4 " + n + (m.Success ? "[" + count + "]" : "") + ";" + (p.Size < 4 ? " // " + p.TypeName : "") + "\n");
            layout.Append("uniform " + n + " " + slot + " " + count + "\n");
            slot += count;
        }
        layout.Append("slots " + slot + "\n");
        return slot == 0 ? "" : "cbuffer " + (cg.IsFragment ? "FragmentParams" : "VertexParams") + " : register(b0, space" + space + ")\n{\n" + sb + "};\n\n";
    }

    // Direct3D matches the stages by register as well as by name, so every shader declares the same full set.
    protected const int VaryingCount = 13;

    protected void AsmParams()
    {
        asm.Append("# " + shaderName + "\n# profile " + (cg.IsFragment ? "sce_fp_rsx" : "sce_vp_rsx") + "\n#\n# parameters\n");
        foreach (CgParam p in cg.Params)
        {
            asm.Append("#   " + (p.IsOutput ? "out " : "in  ") + p.TypeName.PadRight(12) + p.Name);
            if (p.Semantic != "") asm.Append(" : " + p.Semantic);
            if (p.Resource >= 2048 && p.Resource < 2064) asm.Append(" [TEX" + (p.Resource - 2048) + "]");
            if (p.Resource == 2178) asm.Append(" [c" + p.ResourceIndex + "]");
            if (p.Default != null) asm.Append(" = {" + string.Join(", ", p.Default.Select(Lit)) + "}");
            if (!p.Referenced) asm.Append(" (unused)");
            asm.Append("\n");
        }
        asm.Append("\n");
    }

    // The compiler recorded which parameters each program reads, which gives an independent check of the decoding.
    protected void CheckReferences()
    {
        foreach (CgParam p in cg.Params)
        {
            if (cg.Params.Any(q => q.Name.StartsWith(p.Name + "["))) continue;
            bool constant = !p.IsVarying && !p.IsSampler;
            bool expected = p.Referenced && (!cg.IsFragment || !constant || p.Embedded.Count > 0);
            if (used.Contains(p) && !p.Referenced) result.Warnings.Add(p.Name + " is used but marked unreferenced");
            // Matrices and arrays are flagged as a whole, so one used element is enough.
            Match m = ArrayName.Match(p.Name);
            if (m.Success && used.Any(q => q.Name.StartsWith(m.Groups[1].Value + "["))) continue;
            if (!used.Contains(p) && expected) result.Warnings.Add(p.Name + " is marked referenced but never used");
        }
    }
}

class FragmentConverter : Converter
{
    static readonly string[] OpNames = {
        "NOP", "MOV", "MUL", "ADD", "MAD", "DP3", "DP4", "DST", "MIN", "MAX", "SLT", "SGE", "SLE", "SGT",
        "SNE", "SEQ", "FRC", "FLR", "KIL", "PK4", "UP4", "DDX", "DDY", "TEX", "TXP", "TXD", "RCP", "RSQ",
        "EX2", "LG2", "LIT", "LRP", "STR", "SFL", "COS", "SIN", "PK2", "UP2", "POW", "PKB", "UPB", "PK16",
        "UP16", "BEM", "PKG", "UPG", "DP2A", "TXL", "NULL", "TXB", "NULL", "TEXBEM", "TXPBEM", "BEMLUM", "REFL", "TIMESWTEX",
        "DP2", "NRM", "DIV", "DIVSQ", "LIF", "FENCT", "FENCB", "NULL", "BRK", "CAL", "IFE", "LOOP", "REP", "RET" };

    static readonly string[] InputSemantics = {
        "WPOS", "COLOR0", "COLOR1", "FOG", "TEXCOORD0", "TEXCOORD1", "TEXCOORD2", "TEXCOORD3", "TEXCOORD4",
        "TEXCOORD5", "TEXCOORD6", "TEXCOORD7", "TEXCOORD8", "TEXCOORD9", "FACE" };

    static readonly int[] XyzwLanes = { 0, 1, 2, 3 };

    readonly bool outputH0, depthReplace;
    readonly Dictionary<int, CgParam> embedded = new Dictionary<int, CgParam>();
    readonly Dictionary<int, float[]> defaults = new Dictionary<int, float[]>();
    readonly SortedDictionary<int, string> inputs = new SortedDictionary<int, string>();
    readonly SortedDictionary<int, CgParam> samplers = new SortedDictionary<int, CgParam>();
    readonly HashSet<string> helpers = new HashSet<string>();

    // Each R register shares storage with two H registers. This records which view last wrote each 16-bit cell.
    readonly char[] cells = new char[64 * 8];

    int offset;            // byte offset of the current instruction
    uint d, s0, s1, s2;    // current instruction words

    public FragmentConverter(CgBinary cg, string name, bool hlsl) : base(cg, name, hlsl)
    {
        outputH0 = cg.Data[cg.Program + 19] != 0;
        depthReplace = cg.Data[cg.Program + 20] != 0;
        foreach (CgParam p in cg.Params)
            foreach (int e in p.Embedded) embedded[e] = p;
    }

    public ConvertedShader Run()
    {
        AsmParams();
        bool end = false;
        while (!end)
        {
            if (offset + 16 > cg.UcodeSize) throw new InvalidDataException("program has no end marker");
            d = Word(0); s0 = Word(1); s1 = Word(2); s2 = Word(3);
            int op = Bits(d, 24, 6) | (Bit(s1, 31) ? 64 : 0);
            bool flow = op >= 64;
            bool hasConst = !flow && ((s0 & 3) == 2 || (s1 & 3) == 2 || (s2 & 3) == 2);
            end = Bit(d, 0);
            result.Instructions++;
            asm.Append(Disassemble(op) + (end ? " # last instruction" : "") + "\n");
            Translate(op);
            offset += hasConst ? 32 : 16;
        }
        asm.Append("END\n");
        if (offset != cg.UcodeSize) result.Warnings.Add("decoded " + offset + " of " + cg.UcodeSize + " microcode bytes");
        string outputs = WriteOutputs("    ");
        CheckReferences();
        Build(outputs);
        result.Asm = asm.ToString();
        return result;
    }

    uint Word(int n) { return cg.U32Swapped(cg.Ucode + offset + n * 4); }
    uint Src(int n) { return n == 0 ? s0 : n == 1 ? s1 : s2; }
    bool SrcAbs(int n) { return n == 0 ? Bit(s0, 29) : Bit(Src(n), 18); }
    int[] SrcSwizzle(int n) { uint s = Src(n); return new[] { Bits(s, 9, 2), Bits(s, 11, 2), Bits(s, 13, 2), Bits(s, 15, 2) }; }
    int Cond { get { return Bits(s0, 18, 3); } }
    int[] CondSwizzle { get { return new[] { Bits(s0, 21, 2), Bits(s0, 23, 2), Bits(s0, 25, 2), Bits(s0, 27, 2) }; } }
    List<int> Mask() { return XyzwLanes.Where(i => Bit(d, 9 + i)).ToList(); }
    float[] ConstData() { return XyzwLanes.Select(i => CgBinary.F32(Word(4 + i))).ToArray(); }

    // ---- operands ----

    string InputName(int reg)
    {
        string n;
        if (inputs.TryGetValue(reg, out n)) return n;
        if (reg >= InputSemantics.Length) throw Unsupported("input register " + reg);
        CgParam p = cg.Params.FirstOrDefault(q => q.IsVarying && !q.IsOutput && NormalSemantic(q.Semantic) == InputSemantics[reg] && q.Referenced);
        if (p == null) throw new InvalidDataException("no parameter for input " + InputSemantics[reg]);
        used.Add(p);
        return inputs[reg] = NameOf(p);
    }

    internal static string NormalSemantic(string s)
    {
        s = s.ToUpperInvariant();
        if (s == "COL0" || s == "COL1") s = "COLOR" + s[3];
        if (s.StartsWith("TEX") && s.Length == 4) s = "TEXCOORD" + s[3];
        if (s == "COLOR" || s == "TEXCOORD") s += "0";
        if (s == "FOGC") s = "FOG";
        return s;
    }

    // GLSL for the given hardware lanes of operand n.
    string Operand(int n, params int[] lanes) { return Operand(n, (IList<int>)lanes); }

    string Operand(int n, IList<int> lanes)
    {
        uint s = Src(n);
        int[] swz = SrcSwizzle(n);
        List<int> comps = lanes.Select(l => swz[l]).ToList();
        bool neg = Bit(s, 17), abs = SrcAbs(n);
        int prec = Bits(s1, 19 + n * 3, 3);
        string e;

        switch (s & 3)
        {
            case 0:
            {
                int index = Bits(s, 2, 6);
                bool half = Bit(s, 8);
                Sync(index, half, comps);
                string reg = (half ? "h" : "r") + index;
                temps.Add(reg);
                e = Pick(reg, comps);
                break;
            }
            case 1:
            {
                if (Bit(s2, 30)) throw Unsupported("indexed input");
                int reg = Bits(d, 13, 4);
                string name = InputName(reg);
                if (reg == 1 || reg == 2) { e = "clamp(" + Pick(name, comps) + ", 0.0, 1.0)"; prec = 0; }
                else if (reg == 0) e = Pick("gl_FragCoord", comps);
                else if (reg >= 4 && Bit(s2, 31)) e = "(" + Pick(name, comps) + " * gl_FragCoord.w)";
                else e = Pick(name, comps);
                break;
            }
            case 2:
            {
                float[] data = ConstData();
                CgParam p;
                if (!embedded.TryGetValue(offset + 16, out p)) return Precision(Literal(data, comps, abs, neg), prec);
                used.Add(p);
                defaults[cg.Params.IndexOf(p)] = data;
                e = PickUniform((hlsl ? "" : "fp.") + NameOf(p), p.Size, data, comps);
                break;
            }
            default: throw Unsupported("operand type 3");
        }

        if (prec == 4) e = Precision(e, prec);
        if (abs) e = "abs(" + e + ")";
        if (prec != 4) e = Precision(e, prec);
        return neg ? "-" + e : e;
    }

    // Half-float rounding is deliberately not emulated; only modifiers that change the range are kept.
    static string Precision(string e, int prec)
    {
        if (prec == 2) return "clamp(" + e + ", -2.0, 2.0)";
        if (prec == 3) return "clamp(" + e + ", -1.0, 1.0)";
        if (prec == 4) return "clamp(" + e + ", 0.0, 1.0)";
        return e;
    }

    // ---- register aliasing ----

    static IEnumerable<int> CellsOf(int index, bool half, int comp)
    {
        if (half) return new[] { index * 4 + comp };
        return new[] { index * 8 + comp * 2, index * 8 + comp * 2 + 1 };
    }

    void MarkWritten(int index, bool half, IEnumerable<int> comps)
    {
        foreach (int c in comps)
            foreach (int cell in CellsOf(index, half, c)) cells[cell] = half ? 'H' : 'R';
    }

    // If a register is read through the other view than it was written, convert the bits first.
    void Sync(int index, bool half, IEnumerable<int> comps)
    {
        foreach (int c in comps.Distinct())
        {
            char other = half ? 'R' : 'H';
            if (!CellsOf(index, half, c).Any(x => cells[x] == other)) continue;
            if (half)
            {
                string r = "r" + index / 2, h = "h" + index;
                int rc = (index % 2) * 2 + c / 2;
                temps.Add(r); temps.Add(h);
                Line(h + "." + XYZW[c] + " = unpackHalf2x16(floatBitsToUint(" + r + "." + XYZW[rc] + "))." + XYZW[c % 2] + "; // H/R register overlap");
            }
            else
            {
                string h = "h" + (index * 2 + c / 2), r = "r" + index;
                temps.Add(r); temps.Add(h);
                Line(r + "." + XYZW[c] + " = uintBitsToFloat(packHalf2x16(" + h + (c % 2 == 0 ? ".xy" : ".zw") + ")); // H/R register overlap");
            }
            foreach (int cell in CellsOf(index, half, c)) cells[cell] = 'D';
        }
    }

    // ---- instructions ----

    void Translate(int op)
    {
        if (op == 0 || op == 0x3D || op == 0x3E) return;   // NOP, FENCT, FENCB
        if (op == 0x12 || op == 0x45)                      // KIL, RET
        {
            string action = op == 0x12 ? "discard;" : "\n    {\n" + WriteOutputs("        ") + "        return;\n    }";
            if (Cond == 0) return;
            if (Cond == 7) { Line(action.TrimStart('\n', ' ')); return; }
            string cc = "cc" + Bits(s0, 31, 1);
            temps.Add(cc);
            List<int> comps = CondSwizzle.Distinct().ToList();
            string test = Compare(CondOps[Cond], Pick(cc, comps), Splat("0.0", comps.Count), comps.Count);
            Line("if (" + (comps.Count == 1 ? test : "any(" + test + ")") + ") " + action);
            return;
        }
        if (op >= 64) throw Unsupported("flow control " + OpNames[op]);

        List<int> m = Mask();
        bool noDest = Bit(d, 30), setCond = Bit(d, 8);
        if (m.Count == 0 || Cond == 0 || (noDest && !setCond)) return;
        int dest = Bits(d, 1, 6);
        bool half = Bit(d, 7);

        // "MOV R0.x, R0.x" is padding between dependent instructions.
        int[] sw = SrcSwizzle(0);
        if (op == 1 && !setCond && (s0 & 3) == 0 && Bits(s0, 2, 6) == dest && Bit(s0, 8) == half && m.All(l => sw[l] == l) &&
            !Bit(s0, 17) && !SrcAbs(0) && !Bit(d, 31) && Bits(s1, 28, 3) == 0 && Bits(d, 22, 2) < 2) return;

        string v = Value(op, m);

        int scale = Bits(s1, 28, 3);
        if (scale == 4) throw Unsupported("scale 4");
        if (scale != 0) v = "(" + v + ") * " + new[] { "", "2.0", "4.0", "8.0", "", "0.5", "0.25", "0.125" }[scale];
        if (Bit(d, 31)) v = "clamp(" + v + ", 0.0, 1.0)";
        else if (!noDest) v = Precision(v, Bits(d, 22, 2));

        string ccTest = "cc" + Bits(s0, 31, 1), ccDest = "cc" + Bits(s0, 30, 1);
        if (noDest)
        {
            temps.Add(ccDest);
            Assign(ccDest, m, v, Cond, ccTest, CondSwizzle);
            return;
        }
        string reg = (half ? "h" : "r") + dest;
        temps.Add(reg);
        Assign(reg, m, v, Cond, ccTest, CondSwizzle);
        MarkWritten(dest, half, m);
        if (setCond)
        {
            temps.Add(ccDest);
            Assign(ccDest, m, Pick(reg, m), Cond, ccTest, CondSwizzle);
        }
    }

    string Value(int op, List<int> m)
    {
        int n = m.Count;
        switch (op)
        {
            case 0x01: return Operand(0, m);
            case 0x02: return Operand(0, m) + " * " + Operand(1, m);
            case 0x03: return Add(Operand(0, m), Operand(1, m));
            case 0x04: return Add(Operand(0, m) + " * " + Operand(1, m), Operand(2, m));
            case 0x05: return Splat("dot(" + Operand(0, 0, 1, 2) + ", " + Operand(1, 0, 1, 2) + ")", n);
            case 0x06: return Splat("dot(" + Operand(0, 0, 1, 2, 3) + ", " + Operand(1, 0, 1, 2, 3) + ")", n);
            case 0x08: return "min(" + Operand(0, m) + ", " + Operand(1, m) + ")";
            case 0x09: return "max(" + Operand(0, m) + ", " + Operand(1, m) + ")";
            case 0x0A: return SetOn("<", Operand(0, m), Operand(1, m), n);
            case 0x0B: return SetOn(">=", Operand(0, m), Operand(1, m), n);
            case 0x0C: return SetOn("<=", Operand(0, m), Operand(1, m), n);
            case 0x0D: return SetOn(">", Operand(0, m), Operand(1, m), n);
            case 0x0E: return SetOn("!=", Operand(0, m), Operand(1, m), n);
            case 0x0F: return SetOn("==", Operand(0, m), Operand(1, m), n);
            case 0x10: return "fract(" + Operand(0, m) + ")";
            case 0x11: return "floor(" + Operand(0, m) + ")";
            case 0x15: return "dFdx(" + Operand(0, m) + ")";
            case 0x16: return "dFdy(" + Operand(0, m) + ")";
            case 0x17: return Pick(Sample("texture", ""), m);
            case 0x19: return Pick(Sample("textureGrad", null), m);
            case 0x1A: return Splat("1.0 / " + Operand(0, 0), n);
            case 0x1B: return Splat("inversesqrt(abs(" + Operand(0, 0) + "))", n);
            case 0x1C: return Splat("exp2(" + Operand(0, 0) + ")", n);
            case 0x1D: return Splat("log2(" + Operand(0, 0) + ")", n);
            case 0x1F: return "mix(" + Operand(2, m) + ", " + Operand(1, m) + ", " + Operand(0, m) + ")";
            case 0x20: return Splat("1.0", n);
            case 0x21: return Splat("0.0", n);
            case 0x22: return Splat("cos(" + Operand(0, 0) + ")", n);
            case 0x23: return Splat("sin(" + Operand(0, 0) + ")", n);
            case 0x2E: return Splat(Add("dot(" + Operand(0, 0, 1) + ", " + Operand(1, 0, 1) + ")", Operand(2, 0)), n);
            case 0x2F: return Pick(Sample("textureLod", ", " + Operand(0, 3)), m);
            case 0x31: return Pick(Sample("texture", ", " + Operand(0, 3)), m);
            case 0x38: return Splat("dot(" + Operand(0, 0, 1) + ", " + Operand(1, 0, 1) + ")", n);
            case 0x39: return "normalize(" + Operand(0, 0, 1, 2) + ")" + (m.SequenceEqual(new[] { 0, 1, 2 }) ? "" : Swz(m.Select(l => Math.Min(l, 2))));
            case 0x3A: return Operand(0, m) + " / " + Operand(1, 0);
            case 0x3B:
                helpers.Add("divsq" + n);
                return "rsx_divsq(" + Operand(0, m) + ", " + Operand(1, 0) + ")";
        }
        throw Unsupported("instruction " + OpNames[op]);
    }

    // extra == null means explicit gradients from operands 1 and 2.
    string Sample(string func, string extra)
    {
        if (Bit(d, 21)) throw Unsupported("texture expand modifier");
        int unit = Bits(d, 17, 4);
        CgParam p;
        if (!samplers.TryGetValue(unit, out p))
        {
            p = cg.Params.FirstOrDefault(q => q.IsSampler && q.Referenced && q.Resource == 2048 + unit);
            if (p == null) throw new InvalidDataException("no sampler parameter for texture unit " + unit);
            samplers[unit] = p;
            used.Add(p);
        }
        int[] lanes = p.Type == 1067 || p.Type == 1069 ? new[] { 0, 1, 2 } : p.Type == 1065 ? new[] { 0 } : new[] { 0, 1 };
        string name = NameOf(p), coord = Operand(0, lanes);
        // RECT textures are addressed in pixels. Vulkan has no such sampler, so normalise instead.
        string scale = p.Type != 1068 ? "" : hlsl ? " / rectSize(" + name + ")" : " / vec2(textureSize(" + name + ", 0))";
        bool gradient = extra == null;
        if (gradient)
            extra = ", " + Operand(1, lanes) + scale + ", " + Operand(2, lanes) + scale;
        if (hlsl)
        {
            if (p.Type == 1068) helpers.Add("rect");
            string method = gradient ? "SampleGrad" : func == "textureLod" ? "SampleLevel" : extra != "" ? "SampleBias" : "Sample";
            return name + "." + method + "(" + name + "_sampler, " + coord + scale + extra + ")";
        }
        return func + "(" + name + ", " + coord + scale + extra + ")";
    }

    // ---- output ----

    string WriteOutputs(string indent)
    {
        StringBuilder sb = new StringBuilder();
        foreach (CgParam p in cg.Params.Where(q => q.IsOutput && q.Referenced))
        {
            string sem = NormalSemantic(p.Semantic);
            if (sem.StartsWith("DEPTH")) { used.Add(p); continue; }
            if (!sem.StartsWith("COLOR")) throw Unsupported("output semantic " + p.Semantic);
            int target = sem[5] - '0';
            int index = outputH0 ? new[] { 0, 4, 6, 8 }[target] : new[] { 0, 2, 3, 4 }[target];
            string reg = (outputH0 ? "h" : "r") + index;
            Sync(index, outputH0, XyzwLanes);
            temps.Add(reg);
            used.Add(p);
            sb.Append(indent + NameOf(p) + " = " + reg + ";\n");
        }
        if (depthReplace) { Sync(1, false, new[] { 2 }); temps.Add("r1"); sb.Append(indent + "gl_FragDepth = r1.z;\n"); }
        return sb.ToString();
    }

    void BuildHlsl(string outputs)
    {
        StringBuilder g = new StringBuilder(Header("fragment")).Append("\n"), layout = new StringBuilder();
        int slot = 0;
        foreach (CgParam p in samplers.Values)
        {
            // SDL_GPU wants sampler slots without gaps, so these differ from the PS3 texture units.
            string n = NameOf(p), type = p.Type == 1069 ? "TextureCube" : p.Type == 1067 ? "Texture3D" : p.Type == 1065 ? "Texture1D" : "Texture2D";
            g.Append("[[vk::combinedImageSampler]] " + type + "<float4> " + n + " : register(t" + slot + ", space2);" + (p.Type == 1068 ? " // samplerRECT in the original" : "") + "\n");
            g.Append("[[vk::combinedImageSampler]] SamplerState " + n + "_sampler : register(s" + slot + ", space2);\n");
            layout.Append("sampler " + n + " " + slot + "\n");
            slot++;
        }
        g.Append("\n" + HlslUniforms(3, layout));
        if (helpers.Contains("rect"))
            g.Append("float2 rectSize(Texture2D<float4> t)\n{\n    uint w, h;\n    t.GetDimensions(w, h);\n    return float2(w, h);\n}\n\n");
        for (int n = 1; n <= 4; n++)
            if (helpers.Contains("divsq" + n))
                g.Append("// a / sqrt(b), but 0 / sqrt(0) is 0 on RSX\n" + Vec(n) + " rsx_divsq(" + Vec(n) + " a, float b)\n{\n    return select(a == 0.0, " +
                         Splat("0.0", n) + ", a * rsqrt(abs(b)));\n}\n\n");
        List<string> args = new List<string>();
        for (int i = 0; i < VaryingCount; i++)
        {
            string n = inputs.Where(v => v.Key != 0 && VertexConverter.Location(InputSemantics[v.Key]) == i).Select(v => v.Value).FirstOrDefault();
            args.Add("[[vk::location(" + i + ")]] in float4 " + (n ?? "unused" + i) + " : TEXCOORD" + i);
        }
        args.Add("in float4 fragCoord : SV_Position");
        foreach (CgParam p in cg.Params.Where(q => q.IsOutput && NormalSemantic(q.Semantic).StartsWith("COLOR") && used.Contains(q)))
            args.Add("out float4 " + NameOf(p) + " : SV_Target" + NormalSemantic(p.Semantic)[5]);
        if (depthReplace) args.Add("out float depth : SV_Depth");
        g.Append("void main(\n    " + string.Join(",\n    ", args) + ")\n{\n" + TempDeclarations() + "\n" + ToHlsl(body + "\n" + outputs) + "}\n");
        result.Glsl = g.ToString();
        result.Layout = layout.ToString();
    }

    void Build(string outputs)
    {
        if (hlsl) { BuildHlsl(outputs); return; }
        StringBuilder g = new StringBuilder(Header("fragment")).Append("\n");
        foreach (KeyValuePair<int, string> i in inputs)
            if (i.Key != 0) g.Append("layout(location = " + VertexConverter.Location(InputSemantics[i.Key]) + ") in vec4 " + i.Value + "; // " + InputSemantics[i.Key] + "\n");
        foreach (CgParam p in cg.Params.Where(q => q.IsOutput && NormalSemantic(q.Semantic).StartsWith("COLOR") && used.Contains(q)))
            g.Append("layout(location = " + NormalSemantic(p.Semantic)[5] + ") out vec4 " + NameOf(p) + ";\n");
        g.Append("\n");
        foreach (KeyValuePair<int, CgParam> s in samplers)
            g.Append("layout(binding = " + s.Key + ") uniform " +
                     (s.Value.Type == 1068 ? "sampler2D" : s.Value.Type == 1069 ? "samplerCube" : s.Value.TypeName) + " " + NameOf(s.Value) + ";" +
                     (s.Value.Type == 1068 ? " // samplerRECT in the original" : "") + "\n");
        if (samplers.Count > 0) g.Append("\n");
        g.Append(UniformBlock("FragmentParams", 16, p =>
        {
            float[] v;
            return defaults.TryGetValue(cg.Params.IndexOf(p), out v) && v.Take(p.Size).Any(x => x != 0)
                ? " // default " + string.Join(", ", v.Take(p.Size).Select(Lit)) : "";
        }));
        for (int n = 1; n <= 4; n++)
            if (helpers.Contains("divsq" + n))
                g.Append("// a / sqrt(b), but 0 / sqrt(0) is 0 on RSX\n" + Vec(n) + " rsx_divsq(" + Vec(n) + " a, float b)\n{\n    return " +
                         (n == 1 ? "a == 0.0 ? 0.0 : a * inversesqrt(abs(b))" : "mix(a * inversesqrt(abs(b)), " + Vec(n) + "(0.0), equal(a, " + Vec(n) + "(0.0)))") + ";\n}\n\n");
        g.Append("void main()\n{\n" + TempDeclarations() + "\n" + body + "\n" + outputs + "}\n");
        result.Glsl = g.ToString();
    }

    // ---- assembly ----

    string Disassemble(int op)
    {
        string name = op < OpNames.Length ? OpNames[op] : "OP" + op;
        if (op >= 64 || op == 0x12) return name + " (" + CondText() + ");";
        if (op == 0 || op == 0x3D || op == 0x3E) return name + ";";
        List<int> m = Mask();
        string dst = Bit(d, 30) ? "RC" : (Bit(d, 7) ? "H" : "R") + Bits(d, 1, 6);
        string suffix = (Bit(d, 8) ? "C" : "") + (Bit(d, 31) ? "_sat" : "") + new[] { "", "_half", "_fx12", "_fx9" }[Bits(d, 22, 2)] +
                        new[] { "", "_x2", "_x4", "_x8", "_s4", "_d2", "_d4", "_d8" }[Bits(s1, 28, 3)];
        string t = name + suffix + " " + dst + (m.Count == 4 ? "" : Swz(m)) + (Cond == 7 ? "" : " (" + CondText() + ")");
        int count = OperandCount(op);
        for (int i = 0; i < count; i++) t += ", " + AsmOperand(i);
        if (op == 0x17 || op == 0x18 || op == 0x19 || op == 0x2F || op == 0x31) t += ", TEX" + Bits(d, 17, 4);
        return t + ";";
    }

    static int OperandCount(int op)
    {
        if (op == 0x04 || op == 0x19 || op == 0x1F || op == 0x2E) return 3;
        if (op >= 0x02 && op <= 0x0F || op == 0x38 || op == 0x3A || op == 0x3B || op == 0x36) return 2;
        return 1;
    }

    string CondText() { return CondNames[Cond] + (CondSwizzle.SequenceEqual(XyzwLanes) ? "" : Swz(CondSwizzle)); }

    string AsmOperand(int n)
    {
        uint s = Src(n);
        string t;
        if ((s & 3) == 0) t = (Bit(s, 8) ? "H" : "R") + Bits(s, 2, 6);
        else if ((s & 3) == 1) t = (Bit(s2, 31) ? "g" : "f") + "[" + InputSemantics[Math.Min(Bits(d, 13, 4), 14)] + "]";
        else
        {
            CgParam p;
            t = embedded.TryGetValue(offset + 16, out p) ? p.Name : "{" + string.Join(", ", ConstData().Select(Lit)) + "}";
        }
        int[] sw = SrcSwizzle(n);
        if (!sw.SequenceEqual(XyzwLanes)) t += sw.All(x => x == sw[0]) ? "." + XYZW[sw[0]] : Swz(sw);
        if (SrcAbs(n)) t = "|" + t + "|";
        return Bit(s, 17) ? "-" + t : t;
    }
}

class VertexConverter : Converter
{
    static readonly string[] VecNames = {
        "NOP", "MOV", "MUL", "ADD", "MAD", "DP3", "DPH", "DP4", "DST", "MIN", "MAX", "SLT", "SGE", "ARL", "FRC", "FLR",
        "SEQ", "SFL", "SGT", "SLE", "SNE", "STR", "SSG", "NULL", "NULL", "TXL" };
    static readonly string[] ScaNames = {
        "NOP", "MOV", "RCP", "RCC", "RSQ", "EXP", "LOG", "LIT", "BRA", "BRI", "CAL", "CLI", "RET", "LG2",
        "EX2", "SIN", "COS", "BRB", "CLB", "PSH", "POP" };

    // Hardware result registers. TEXCOORD8 and 9 use the slots left over after the other outputs.
    static readonly string[] OutputSemantics = {
        "POSITION", "COLOR0", "COLOR1", "BCOL0", "BCOL1", "FOG", "TEXCOORD9", "TEXCOORD0", "TEXCOORD1", "TEXCOORD2",
        "TEXCOORD3", "TEXCOORD4", "TEXCOORD5", "TEXCOORD6", "TEXCOORD7", "TEXCOORD8" };

    static readonly int[] XyzwLanes = { 0, 1, 2, 3 };

    readonly Dictionary<int, CgParam> constants = new Dictionary<int, CgParam>();
    readonly SortedDictionary<int, string> inputs = new SortedDictionary<int, string>();
    readonly SortedDictionary<int, string> outputs = new SortedDictionary<int, string>();
    readonly uint[] src = new uint[3];
    uint d0, d1, d2, d3;
    int scalarTemps;

    public VertexConverter(CgBinary cg, string name, bool hlsl) : base(cg, name, hlsl)
    {
        foreach (CgParam p in cg.Params.Where(q => q.Resource == 2178))
            if (!cg.Params.Any(q => q.Name.StartsWith(p.Name + "["))) constants[p.ResourceIndex] = p;
    }

    // Varying locations shared by both stages.
    public static int Location(string semantic)
    {
        if (semantic.StartsWith("TEXCOORD")) return semantic[8] - '0';
        switch (semantic)
        {
            case "COLOR0": return 10;
            case "COLOR1": return 11;
            case "FOG": return 12;
            case "BCOL0": return 13;
            case "BCOL1": return 14;
        }
        throw Unsupported("varying " + semantic);
    }

    public ConvertedShader Run()
    {
        AsmParams();
        bool end = false;
        int offset = 0;
        while (!end)
        {
            if (offset + 16 > cg.UcodeSize) throw new InvalidDataException("program has no end marker");
            int p = cg.Ucode + offset;
            d0 = cg.U32(p); d1 = cg.U32(p + 4); d2 = cg.U32(p + 8); d3 = cg.U32(p + 12);
            src[0] = (d1 & 0xFF) << 9 | d2 >> 23;
            src[1] = d2 >> 6 & 0x1FFFF;
            src[2] = (d2 & 0x3F) << 11 | d3 >> 21;
            end = Bit(d3, 0);
            result.Instructions++;
            offset += 16;
            Disassemble(end);
            Translate();
        }
        asm.Append("END\n");
        if (offset != cg.UcodeSize) result.Warnings.Add("decoded " + offset + " of " + cg.UcodeSize + " microcode bytes");
        CheckReferences();
        Build();
        result.Asm = asm.ToString();
        return result;
    }

    int VecOp { get { return Bits(d1, 22, 5); } }
    int ScaOp { get { return Bits(d1, 27, 5); } }
    int Cond { get { return Bit(d0, 13) ? Bits(d0, 10, 3) : 7; } }
    int[] CondSwizzle { get { return new[] { Bits(d0, 8, 2), Bits(d0, 6, 2), Bits(d0, 4, 2), Bits(d0, 2, 2) }; } }
    int VecTemp { get { return Bits(d0, 15, 6); } }
    int ScaTemp { get { return Bits(d3, 7, 6); } }
    int OutReg { get { return Bits(d3, 2, 5); } }
    bool VecResult { get { return Bit(d0, 30); } }
    List<int> VecMask() { return XyzwLanes.Where(i => Bit(d3, 16 - i)).ToList(); }
    List<int> ScaMask() { return XyzwLanes.Where(i => Bit(d3, 20 - i)).ToList(); }
    int[] Swizzle(int n) { return new[] { Bits(src[n], 14, 2), Bits(src[n], 12, 2), Bits(src[n], 10, 2), Bits(src[n], 8, 2) }; }

    string Operand(int n, params int[] lanes) { return Operand(n, (IList<int>)lanes); }

    string Operand(int n, IList<int> lanes)
    {
        int[] sw = Swizzle(n);
        List<int> comps = lanes.Select(l => sw[l]).ToList();
        bool abs = Bit(d0, 21 + n), neg = Bit(src[n], 16);
        string e;
        switch (src[n] & 3)
        {
            case 1:
            {
                string reg = "r" + Bits(src[n], 2, 6);
                temps.Add(reg);
                e = Pick(reg, comps);
                break;
            }
            case 2: e = Pick(InputName(Bits(d1, 8, 4)), comps); break;
            case 3:
            {
                if (Bit(d3, 1)) throw Unsupported("indexed constant");
                CgParam p;
                int index = Bits(d1, 12, 10);
                if (!constants.TryGetValue(index, out p)) throw new InvalidDataException("no parameter for c[" + index + "]");
                used.Add(p);
                if (p.IsLiteral) return Literal(p.Default, comps, abs, neg);
                e = PickUniform((hlsl ? "" : "vp.") + NameOf(p), p.Size, new float[4], comps);
                break;
            }
            default: throw Unsupported("operand type 0");
        }
        if (abs) e = "abs(" + e + ")";
        return neg ? "-" + e : e;
    }

    string InputName(int attr)
    {
        string n;
        if (inputs.TryGetValue(attr, out n)) return n;
        CgParam p = cg.Params.FirstOrDefault(q => q.IsVarying && !q.IsOutput && q.Resource == 2113 + attr);
        if (p == null) throw new InvalidDataException("no parameter for vertex attribute " + attr);
        used.Add(p);
        return inputs[attr] = NameOf(p);
    }

    string OutputName(int reg)
    {
        string n;
        if (outputs.TryGetValue(reg, out n)) return n;
        if (reg >= OutputSemantics.Length) throw Unsupported("output register " + reg);
        CgParam p = cg.Params.FirstOrDefault(q => q.IsVarying && q.IsOutput && OutputSemantic(q.Semantic) == OutputSemantics[reg]);
        if (p == null) throw new InvalidDataException("no parameter for output " + OutputSemantics[reg]);
        used.Add(p);
        return outputs[reg] = reg == 0 ? "gl_Position" : NameOf(p);
    }

    static string OutputSemantic(string s)
    {
        s = FragmentConverter.NormalSemantic(s);
        return s == "POSITION0" || s == "HPOS" ? "POSITION" : s;
    }

    void Translate()
    {
        // Both halves of an instruction read their operands before either writes.
        string scalar = ScaOp == 0 ? null : ScalarValue();
        List<int> vm = VecMask(), sm = ScaMask();
        if (scalar != null && VecOp != 0 && (src[2] & 3) == 1 && Bits(src[2], 2, 6) == VecTemp && vm.Contains(Swizzle(2)[0]))
        {
            string t = "s" + scalarTemps++;
            Line("float " + t + " = " + scalar + ";");
            scalar = t;
        }
        if (VecOp != 0 && vm.Count > 0) Store(vm, VecValue(vm), VecResult, VecTemp);
        if (scalar != null && sm.Count > 0) Store(sm, Splat(scalar, sm.Count), !VecResult, ScaTemp);
    }

    void Store(List<int> m, string v, bool toOutput, int temp)
    {
        if (Cond == 0) return;
        if (Bit(d0, 26)) v = "clamp(" + v + ", 0.0, 1.0)";
        List<string> targets = new List<string>();
        if (temp != 63) { targets.Add("r" + temp); temps.Add("r" + temp); }
        if (toOutput && OutReg != 31) targets.Add(OutputName(OutReg));
        bool c0 = Bit(d0, 14), c1 = Bit(d0, 29);
        if (c0 && c1 || targets.Count == 0 && (c0 || c1))
        {
            // Written last because the other targets may be predicated on the old value.
            string cc = "cc" + Bits(d0, 25, 1);
            temps.Add(cc);
            targets.Add(cc);
        }
        if (targets.Count == 0) throw Unsupported("instruction without a destination");
        for (int i = 0; i < targets.Count; i++)
            Assign(targets[i], m, i == 0 ? v : Pick(targets[0], m), Cond, "cc" + Bits(d0, 25, 1), CondSwizzle);
    }

    string VecValue(List<int> m)
    {
        int n = m.Count;
        switch (VecOp)
        {
            case 0x01: return Operand(0, m);
            case 0x02: return Operand(0, m) + " * " + Operand(1, m);
            case 0x03: return Add(Operand(0, m), Operand(2, m));
            case 0x04: return Add(Operand(0, m) + " * " + Operand(1, m), Operand(2, m));
            case 0x05: return Splat("dot(" + Operand(0, 0, 1, 2) + ", " + Operand(1, 0, 1, 2) + ")", n);
            case 0x06: return Splat(Add("dot(" + Operand(0, 0, 1, 2) + ", " + Operand(1, 0, 1, 2) + ")", Operand(1, 3)), n);
            case 0x07: return Splat("dot(" + Operand(0, 0, 1, 2, 3) + ", " + Operand(1, 0, 1, 2, 3) + ")", n);
            case 0x09: return "min(" + Operand(0, m) + ", " + Operand(1, m) + ")";
            case 0x0A: return "max(" + Operand(0, m) + ", " + Operand(1, m) + ")";
            case 0x0B: return SetOn("<", Operand(0, m), Operand(1, m), n);
            case 0x0C: return SetOn(">=", Operand(0, m), Operand(1, m), n);
            case 0x0E: return "fract(" + Operand(0, m) + ")";
            case 0x0F: return "floor(" + Operand(0, m) + ")";
            case 0x10: return SetOn("==", Operand(0, m), Operand(1, m), n);
            case 0x11: return Splat("0.0", n);
            case 0x12: return SetOn(">", Operand(0, m), Operand(1, m), n);
            case 0x13: return SetOn("<=", Operand(0, m), Operand(1, m), n);
            case 0x14: return SetOn("!=", Operand(0, m), Operand(1, m), n);
            case 0x15: return Splat("1.0", n);
            case 0x16: return "sign(" + Operand(0, m) + ")";
        }
        throw Unsupported("vector instruction " + VecNames[VecOp]);
    }

    string ScalarValue()
    {
        string x = Operand(2, 0);
        switch (ScaOp)
        {
            case 0x01: return x;
            case 0x02: return "1.0 / " + x;
            case 0x03: return "clamp(1.0 / " + x + ", 5.42101e-20, 1.884467e19)";
            case 0x04: return "inversesqrt(abs(" + x + "))";
            case 0x0D: return "log2(" + x + ")";
            case 0x0E: return "exp2(" + x + ")";
            case 0x0F: return "sin(" + x + ")";
            case 0x10: return "cos(" + x + ")";
        }
        throw Unsupported("scalar instruction " + ScaNames[ScaOp]);
    }

    void BuildHlsl()
    {
        StringBuilder g = new StringBuilder(Header("vertex")).Append("\n"), layout = new StringBuilder(), init = new StringBuilder();
        g.Append(HlslUniforms(1, layout));
        List<string> args = new List<string>();
        foreach (KeyValuePair<int, string> i in inputs)
        {
            args.Add("[[vk::location(" + i.Key + ")]] in float4 " + i.Value + " : TEXCOORD" + i.Key);
            layout.Append("input " + i.Value + " " + i.Key + "\n");
        }
        if (outputs.Keys.Any(o => o != 0 && Location(OutputSemantics[o]) >= VaryingCount)) throw Unsupported("back colours in HLSL");
        for (int i = 0; i < VaryingCount; i++)
        {
            string n = outputs.Where(o => o.Key != 0 && Location(OutputSemantics[o.Key]) == i).Select(o => o.Value).FirstOrDefault() ?? "unused" + i;
            args.Add("[[vk::location(" + i + ")]] out float4 " + n + " : TEXCOORD" + i);
            init.Append("    " + n + " = float4(0.0, 0.0, 0.0, 1.0);\n");
        }
        args.Add("out float4 position : SV_Position");
        init.Append("    position = float4(0.0, 0.0, 0.0, 1.0);\n");
        g.Append("void main(\n    " + string.Join(",\n    ", args) + ")\n{\n" + TempDeclarations() + init + "\n" + ToHlsl(body.ToString()) + "}\n");
        result.Glsl = g.ToString();
        result.Layout = layout.ToString();
    }

    void Build()
    {
        if (hlsl) { BuildHlsl(); return; }
        StringBuilder g = new StringBuilder(Header("vertex")).Append("\n");
        foreach (KeyValuePair<int, string> i in inputs) g.Append("layout(location = " + i.Key + ") in vec4 " + i.Value + ";\n");
        g.Append("\n");
        foreach (KeyValuePair<int, string> o in outputs.Where(o => o.Key != 0).OrderBy(o => Location(OutputSemantics[o.Key])))
            g.Append("layout(location = " + Location(OutputSemantics[o.Key]) + ") out vec4 " + o.Value + "; // " + OutputSemantics[o.Key] + "\n");
        g.Append("\n" + UniformBlock("VertexParams", 17, p => "") + "void main()\n{\n" + TempDeclarations());
        foreach (string o in outputs.Values) g.Append("    " + o + " = vec4(0.0, 0.0, 0.0, 1.0);\n");
        g.Append("\n" + body + "}\n");
        result.Glsl = g.ToString();
    }

    void Disassemble(bool end)
    {
        List<string> parts = new List<string>();
        string cond = Cond == 7 ? "" : " (" + CondNames[Cond] + (CondSwizzle.SequenceEqual(XyzwLanes) ? "" : Swz(CondSwizzle)) + ")";
        string suffix = (Bit(d0, 14) && Bit(d0, 29) ? "C" : "") + (Bit(d0, 26) ? "_sat" : "");
        if (VecOp != 0)
        {
            int[] ops = VecOp == 3 ? new[] { 0, 2 } : VecOp == 4 ? new[] { 0, 1, 2 } : VecOp == 1 || VecOp >= 0x0D && VecOp <= 0x0F ? new[] { 0 } : new[] { 0, 1 };
            parts.Add(VecNames[VecOp] + suffix + " " + AsmDest(VecResult, VecTemp, VecMask()) + cond + ", " + string.Join(", ", ops.Select(AsmOperand)));
        }
        if (ScaOp != 0)
            parts.Add((ScaOp < ScaNames.Length ? ScaNames[ScaOp] : "OP" + ScaOp) + suffix + " " + AsmDest(!VecResult, ScaTemp, ScaMask()) + cond + ", " + AsmOperand(2));
        asm.Append((parts.Count == 0 ? "NOP" : string.Join("; ", parts)) + ";" + (end ? " # last instruction" : "") + "\n");
    }

    string AsmDest(bool toOutput, int temp, List<int> m)
    {
        List<string> t = new List<string>();
        string mask = m.Count == 4 ? "" : Swz(m);
        if (toOutput && OutReg != 31) t.Add("o[" + (OutReg < OutputSemantics.Length ? OutputSemantics[OutReg] : OutReg.ToString()) + "]" + mask);
        if (temp != 63) t.Add("R" + temp + mask);
        return t.Count == 0 ? "RC" + mask : string.Join(" ", t);
    }

    string AsmOperand(int n)
    {
        string t;
        int type = (int)(src[n] & 3);
        if (type == 1) t = "R" + Bits(src[n], 2, 6);
        else if (type == 2) t = "v[" + Bits(d1, 8, 4) + "]";
        else
        {
            CgParam p;
            int index = Bits(d1, 12, 10);
            t = "c[" + index + "]" + (constants.TryGetValue(index, out p) && !p.IsLiteral ? "<" + p.Name + ">" : "");
        }
        int[] sw = Swizzle(n);
        if (!sw.SequenceEqual(XyzwLanes)) t += sw.All(x => x == sw[0]) ? "." + XYZW[sw[0]] : Swz(sw);
        if (Bit(d0, 21 + n)) t = "|" + t + "|";
        return Bit(src[n], 16) ? "-" + t : t;
    }
}

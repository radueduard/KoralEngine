// Functions: what a ScriptFunction node of the graph calls, written in a script.

using System.Globalization;
using System.Reflection;
using System.Runtime.InteropServices;

namespace Koral.Engine;

/// <summary>
/// A class of functions for the graph: each a ScriptFunction node can call, named in its <c>function</c> as
/// <c>&lt;Class&gt;.&lt;function&gt;</c>. One is a public static function marked <see cref="GraphFunctionAttribute"/>: its
/// arguments are the node's inputs, by name, starting as their defaults say, and what it returns is the node's <c>out</c>.
/// Each is a number, a bool, a vector or a <c>Mat4</c>, or an array of them — a light's six cameras, <c>Mat4[]</c>: a list
/// to the graph, for a Group, a Repeat, a Zip. Wired from a loop — a Grid, a ForEach — it is called once an element.
/// It is to read nothing but its arguments: it is called again only when one of them changes.
/// <code>
/// public sealed class Field : GraphFunctions
/// {
///     [GraphFunction]
///     public static Mat4 Post(int index, float spacing = 2f) => KMath.Translation(new Vec3(index * spacing, 0f, 0f));
/// }
/// </code>
/// </summary>
public abstract class GraphFunctions;

/// <summary>Marks a <see cref="GraphFunctions"/> class's public static function one a ScriptFunction node can call.</summary>
[AttributeUsage(AttributeTargets.Method)]
public sealed class GraphFunctionAttribute : Attribute;

/// <summary>What goes between a graph's function and the engine: each value as its numbers.</summary>
internal static class FunctionValues
{
    /// <summary>What an argument or a result of <paramref name="type"/> is to the engine, and how many numbers; null for what it cannot be.</summary>
    public static (string Name, int Width)? Of(Type type) =>
        type.IsSZArray ? (!type.GetElementType()!.IsArray && Of(type.GetElementType()!) is { } one ? ($"{one.Name}[]", one.Width) : null)
        : type == typeof(float) ? ("Float", 1) : type == typeof(double) ? ("Double", 1) : type == typeof(int) ? ("Int", 1)
        : type == typeof(uint) ? ("UInt", 1) : type == typeof(bool) ? ("Bool", 1)
        : type == typeof(Vec2) ? ("Vec2", 2) : type == typeof(Vec3) ? ("Vec3", 3) : type == typeof(Vec4) ? ("Vec4", 4)
        : type == typeof(Mat4) ? ("Mat4", 16) : null;

    /// <summary>An argument's default, as JSON. Null for none.</summary>
    public static string? Initial(ParameterInfo parameter) => !parameter.HasDefaultValue ? null : parameter.DefaultValue switch
    {
        bool on => on ? "true" : "false",
        IFormattable number => number.ToString(null, CultureInfo.InvariantCulture),
        _ => null,
    };

    public static object From(ReadOnlySpan<double> n, Type type)
    {
        if (type.IsArray)
        {
            var of = type.GetElementType()!;
            var width = Of(of)!.Value.Width;
            var all = Array.CreateInstance(of, n.Length / width);
            for (var i = 0; i < all.Length; ++i) all.SetValue(From(n.Slice(i * width, width), of), i);
            return all;
        }
        if (type == typeof(float)) return (float)n[0];
        if (type == typeof(int)) return (int)Math.Clamp(n[0], int.MinValue, int.MaxValue);
        if (type == typeof(uint)) return (uint)Math.Clamp(n[0], 0.0, uint.MaxValue);
        if (type == typeof(bool)) return n[0] != 0.0;
        if (type == typeof(Vec2)) return new Vec2((float)n[0], (float)n[1]);
        if (type == typeof(Vec3)) return new Vec3((float)n[0], (float)n[1], (float)n[2]);
        if (type == typeof(Vec4)) return new Vec4((float)n[0], (float)n[1], (float)n[2], (float)n[3]);
        if (type == typeof(Mat4))
        {
            var matrix = default(Mat4);
            var floats = MemoryMarshal.Cast<Mat4, float>(MemoryMarshal.CreateSpan(ref matrix, 1));
            for (var i = 0; i < 16; ++i) floats[i] = (float)n[i];
            return matrix;
        }
        return n[0];
    }

    public static void Into(object? value, Span<double> n)
    {
        switch (value)
        {
            case float f: n[0] = f; break;
            case double d: n[0] = d; break;
            case int i: n[0] = i; break;
            case uint u: n[0] = u; break;
            case bool on: n[0] = on ? 1.0 : 0.0; break;
            case Vec2 v: n[0] = v.X; n[1] = v.Y; break;
            case Vec3 v: n[0] = v.X; n[1] = v.Y; n[2] = v.Z; break;
            case Vec4 v: n[0] = v.X; n[1] = v.Y; n[2] = v.Z; n[3] = v.W; break;
            case Mat4 m:
                var floats = MemoryMarshal.Cast<Mat4, float>(MemoryMarshal.CreateReadOnlySpan(ref m, 1));
                for (var i = 0; i < 16; ++i) n[i] = floats[i];
                break;
        }
    }
}

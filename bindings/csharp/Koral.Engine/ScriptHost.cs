using System.Collections.Immutable;
using System.Reflection;
using System.Reflection.Metadata;
using System.Reflection.Metadata.Ecma335;
using System.Reflection.PortableExecutable;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Runtime.Loader;
using System.Text;
using System.Text.Json;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.CSharp.Syntax;
using Microsoft.CodeAnalysis.Emit;
using Microsoft.CodeAnalysis.Text;

namespace Koral.Engine;

/// <summary>
/// A project's scripts, running in a scene: compiled from the <c>.cs</c> files of a folder, each <see cref="Setup"/>
/// class registered with the engine as a component, and all of it compiled and registered again when a file changes.
/// </summary>
/// <remarks>
/// <para>
/// The scripts are compiled together, with <c>System</c>, <c>System.Linq</c>, <c>System.Collections.Generic</c>,
/// <c>Koral</c> and <c>Koral.Engine</c> already in scope. Every public, concrete class deriving from
/// <see cref="Setup"/> is a script, named by its class (or its <see cref="ScriptNameAttribute"/>).
/// </para>
/// <para>
/// <see cref="Poll"/>, between frames, notices when the folder changed and has stopped changing, and loads it again.
/// The data is the engine's, so it stays: each entity keeps the fields whose name and type are the same, a new field
/// starts at zero, and a script that was started is not started again. Scripts that do not compile change nothing:
/// the ones running carry on, and the errors are logged.
/// </para>
/// <para>
/// An edit inside functions' bodies only — no field, signature, constructor or file changed, none added — is applied to
/// the code that runs, in place (where .NET allows it: <c>DOTNET_MODIFIABLE_ASSEMBLIES=debug</c>, which the editor and
/// the player set): the objects are the same, what they hold privately is kept, and nothing is registered again. An edit
/// that would add to the code — a lambda, a query, a function — is loaded as any other.
/// </para>
/// </remarks>
public sealed unsafe class ScriptHost : IDisposable
{
    private readonly World _world;
    private ScriptContext? _context;
    private readonly Dictionary<string, Registered> _registered = [];
    private readonly Dictionary<string, RegisteredResource> _resources = [];
    private readonly Dictionary<string, RegisteredPass> _passes = [];
    private readonly Dictionary<string, RegisteredCondition> _conditions = [];
    private readonly Dictionary<string, RegisteredFunction> _functions = [];

    /// <summary>The conditions the scripts declare, by the name a node's <c>conditions</c> gives them: <c>&lt;Class&gt;.&lt;function&gt;</c>.</summary>
    public IReadOnlyCollection<string> ConditionNames => _conditions.Keys;
    /// <summary>The functions the scripts declare for the graph, by the name a ScriptFunction node gives them: <c>&lt;Class&gt;.&lt;function&gt;</c>.</summary>
    public IReadOnlyCollection<string> FunctionNames => _functions.Keys;
    private string _snapshot = "", _pending = "";
    private DateTime _pendingSince, _lastPoll;
    private int _generation;
    private Running? _running;

    /// <summary>Runs the scripts of <paramref name="directory"/> on the entities of <paramref name="world"/>.</summary>
    public ScriptHost(World world, string directory)
    {
        _world = world;
        Directory = Path.GetFullPath(directory);
    }

    /// <summary>Where the scripts are.</summary>
    public string Directory { get; }
    /// <summary>The scripts there are now, by name.</summary>
    public IReadOnlyCollection<string> Scripts => _registered.Keys;
    /// <summary>The scripts that make resources there are now, by name: what the graph's Script nodes can name.</summary>
    public IReadOnlyCollection<string> ResourceScripts => _resources.Keys;
    /// <summary>The scripts that say what a pass does there are now, by name: what the graph's ScriptPass nodes can name.</summary>
    public IReadOnlyCollection<string> PassScripts => _passes.Keys;
    /// <summary>How many times the scripts have been loaded.</summary>
    public int Generation => _generation;
    /// <summary>How many edits were applied to the code that runs, in place, rather than loaded.</summary>
    public int Edits { get; private set; }
    /// <summary>The errors of the last build that failed; empty once one succeeds.</summary>
    public IReadOnlyList<string> Errors { get; private set; } = [];
    /// <summary>How long the files must have stopped changing before they are loaded again.</summary>
    public TimeSpan SettleTime { get; set; } = TimeSpan.FromMilliseconds(300);
    /// <summary>How often <see cref="Poll"/> looks at the files.</summary>
    public TimeSpan PollInterval { get; set; } = TimeSpan.FromMilliseconds(250);
    /// <summary>The last unloaded build's context, for as long as something still holds it. For tests.</summary>
    public WeakReference? PreviousContext { get; private set; }

    /// <summary>Compiles and registers the scripts. False, with <see cref="Errors"/>, when they do not compile. A folder with no scripts is fine.</summary>
    public bool Load()
    {
        _snapshot = Snapshot();
        return Reload();
    }

    /// <summary>Between frames: loads the scripts again when the files changed and have settled. True when it did.</summary>
    public bool Poll()
    {
        var now = DateTime.UtcNow;
        if (now - _lastPoll < PollInterval) return false;
        _lastPoll = now;
        var snapshot = Snapshot();
        if (snapshot == _snapshot) { _pending = ""; return false; }
        if (snapshot != _pending) { _pending = snapshot; _pendingSince = now; return false; }
        if (now - _pendingSince < SettleTime) return false;
        _snapshot = snapshot;
        _pending = "";
        return Reload();
    }

    /// <summary>Loads the scripts as they are now. False, changing nothing, when they do not compile.</summary>
    public bool Reload()
    {
        if (ApplyInPlace())
        {
            if (_world.Shown.Count > 0) Koral.UI.Ui.ReassembleAll();     // an edited Build, shown at once
            return true;
        }

        ScriptContext context;
        List<Type> types;
        Running? running;
        try
        {
            (context, types, running) = Build();
        }
        catch (ScriptBuildException e)
        {
            Errors = e.Errors;
            Log.Error($"[scripts] they did not compile; what was running carries on.\n{string.Join('\n', e.Errors)}");
            return false;
        }

        // The layouts first: a field a script cannot keep is an error like one of the compiler's, and changes nothing.
        var layouts = new List<(Type Type, ScriptLayout Layout)>();
        var conditionTypes = types.Where(t => t.IsSubclassOf(typeof(Conditions))).ToList();
        var functionTypes = types.Where(t => t.IsSubclassOf(typeof(GraphFunctions))).ToList();
        try
        {
            foreach (var type in types.Except(conditionTypes).Except(functionTypes)) layouts.Add((type, ScriptLayout.Of(type)));
        }
        catch (EngineException e)
        {
            Errors = [e.Message];
            Log.Error($"[scripts] {e.Message}");
            Unload(context);
            return false;
        }

        // The code that is going stops being called before its functions go. Its data stays where it is.
        var gone = _registered.Keys.Concat(_resources.Keys).Concat(_passes.Keys).Except(layouts.Select(l => l.Layout.Name)).ToList();
        foreach (var registered in _registered.Values) Native.kengine_script_unregister(_world.Document, registered.Layout.Name);
        foreach (var registered in _registered.Values) registered.Free();
        _registered.Clear();
        _world.CloseInterfaces();
        foreach (var resource in _resources.Values) Native.kengine_resource_script_unregister(_world.Document, resource.Layout.Name);
        foreach (var resource in _resources.Values) resource.Free();
        _resources.Clear();
        foreach (var pass in _passes.Values) Native.kengine_pass_script_unregister(_world.Document, pass.Layout.Name);
        foreach (var pass in _passes.Values) pass.Free();
        _passes.Clear();
        UnregisterConditions();
        UnregisterFunctions();

        var failed = new List<string>();
        // Each [GraphFunction] function of a GraphFunctions class: one a ScriptFunction node can call.
        foreach (var type in functionTypes)
            foreach (var method in type.GetMethods(BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static | BindingFlags.Instance | BindingFlags.DeclaredOnly))
            {
                if (method.GetCustomAttribute<GraphFunctionAttribute>() is null) continue;
                var function = new RegisteredFunction(_world, $"{type.Name}.{method.Name}", method);
                if (function.Problem is { } problem) { failed.Add($"{function.Name}: {problem}"); continue; }
                if (_functions.ContainsKey(function.Name)) { failed.Add($"{function.Name}: there is another of that name — a graph's function has no overloads"); continue; }
                if (function.Register()) _functions[function.Name] = function;
                else { failed.Add($"{function.Name}: {Native.LastError()}"); function.Free(); }
            }
        // Each [Condition(N)] function of a Conditions class: one the graph's ForEach and Filter nodes can name.
        foreach (var type in conditionTypes)
            foreach (var method in type.GetMethods(BindingFlags.Public | BindingFlags.Static | BindingFlags.DeclaredOnly))
            {
                if (method.GetCustomAttribute<ConditionAttribute>() is not { } marked) continue;
                var condition = new RegisteredCondition(_world, $"{type.Name}.{method.Name}", method, marked.Components);
                if (condition.Problem is { } problem) { failed.Add($"{condition.Name}: {problem}"); continue; }
                if (_conditions.ContainsKey(condition.Name)) { failed.Add($"{condition.Name}: there is another of that name — a condition's function has no overloads"); continue; }
                if (condition.Register()) _conditions[condition.Name] = condition;
                else { failed.Add($"{condition.Name}: {Native.LastError()}"); condition.Free(); }
            }
        foreach (var (type, layout) in layouts)
        {
            // One that says what a pass does is a ScriptPass node's to run, and no component.
            if (type.IsSubclassOf(typeof(PassScript)))
            {
                var pass = new RegisteredPass(_world, type, layout);
                string? why;
                try { why = pass.Problem ?? (pass.Register() ? null : Native.LastError()); }
                catch (TargetInvocationException e) { why = $"making one threw {e.InnerException?.GetType().Name}: {e.InnerException?.Message}"; }
                if (why is null) _passes[layout.Name] = pass;
                else { failed.Add($"{layout.Name}: {why}"); pass.Free(); }
                continue;
            }
            // One that makes resources is a Script node's to run, and no component.
            if (type.IsSubclassOf(typeof(ResourceScript)))
            {
                var resource = new RegisteredResource(_world, type, layout);
                string? why;
                try { why = resource.Register() ? null : Native.LastError(); }
                catch (TargetInvocationException e) { why = $"making one threw {e.InnerException?.GetType().Name}: {e.InnerException?.Message}"; }
                if (why is null) _resources[layout.Name] = resource;
                else { failed.Add($"{layout.Name}: {why}"); resource.Free(); }
                continue;
            }
            var registered = new Registered(_world, type, layout);
            if (registered.Register()) _registered[layout.Name] = registered;
            else { failed.Add($"{layout.Name}: {Native.LastError()}"); registered.Free(); }
        }
        var previous = _context;
        _context = context;
        _running = running;
        ++_generation;
        Errors = failed;
        if (previous is not null) Unload(previous);
        foreach (var error in failed) Log.Error($"[scripts] {error}");
        Log.Info($"[scripts] loaded: {(_registered.Count + _resources.Count + _passes.Count == 0 ? "none" : string.Join(", ", _registered.Keys.Concat(_resources.Keys).Concat(_passes.Keys).Order()))}"
                 + (gone.Count > 0 ? $" (gone: {string.Join(", ", gone)})" : ""));
        return true;
    }

    public void Dispose()
    {
        foreach (var registered in _registered.Values)
        {
            Native.kengine_script_unregister(_world.Document, registered.Layout.Name);
            registered.Free();
        }
        _registered.Clear();
        _world.CloseInterfaces();
        foreach (var resource in _resources.Values)
        {
            Native.kengine_resource_script_unregister(_world.Document, resource.Layout.Name);
            resource.Free();
        }
        _resources.Clear();
        foreach (var pass in _passes.Values)
        {
            Native.kengine_pass_script_unregister(_world.Document, pass.Layout.Name);
            pass.Free();
        }
        _passes.Clear();
        UnregisterConditions();
        UnregisterFunctions();
        if (_context is not null) Unload(_context);
        _context = null;
        _running = null;
    }

    private void UnregisterConditions()
    {
        foreach (var condition in _conditions.Values)
        {
            Native.kengine_condition_unregister(_world.Document, condition.Name);
            condition.Free();
        }
        _conditions.Clear();
    }

    private void UnregisterFunctions()
    {
        foreach (var function in _functions.Values)
        {
            Native.kengine_function_unregister(_world.Document, function.Name);
            function.Free();
        }
        _functions.Clear();
    }

    // ---- one function of the graph's, registered ---------------------------------------------------------------

    /// <summary>A GraphFunctions class's [GraphFunction] function, as a ScriptFunction node calls it.</summary>
    private sealed unsafe class RegisteredFunction
    {
        private readonly World _world;
        private readonly MethodInfo _method;
        private readonly ParameterInfo[] _parameters;
        private readonly (Type Type, int Width)[] _takes;
        private readonly object[] _arguments;       // kept: it is called once an element of a loop
        private readonly int _returns;              // how many numbers: each, of an array
        private double* _list;                      // an array it returned: the engine reads it before the next call
        private int _room;
        private MethodInvoker? _invoker;
        private GCHandle _self;
        private IntPtr _error;      // why the last call could not be: the engine reads it before the next
        private bool _complained;

        public string Name { get; }
        /// <summary>Why it cannot be one: what is wrong with how it is written. Null when nothing is.</summary>
        public string? Problem { get; }

        public RegisteredFunction(World world, string name, MethodInfo method)
        {
            const string can = "a number (float, double, int, uint), a bool, a Vec2, Vec3 or Vec4, or a Mat4, or an array of them";
            _world = world;
            Name = name;
            _method = method;
            _parameters = method.GetParameters();
            _takes = new (Type, int)[_parameters.Length];
            _arguments = new object[_parameters.Length];
            _returns = FunctionValues.Of(method.ReturnType)?.Width ?? 0;
            if (!method.IsStatic || !method.IsPublic) Problem = "a graph's function is public and static";
            else if (FunctionValues.Of(method.ReturnType) is null) Problem = $"it returns a {method.ReturnType.Name}: what it returns is {can}";
            for (var i = 0; i < _parameters.Length && Problem is null; ++i)
            {
                var type = _parameters[i].ParameterType;
                if (FunctionValues.Of(type) is { } known) _takes[i] = (type, known.Width);
                else Problem = $"its argument '{_parameters[i].Name}' is a {type.Name}: an argument is {can}";
            }
        }

        public bool Register()
        {
            _invoker = MethodInvoker.Create(_method);
            _self = GCHandle.Alloc(this);
            var callbacks = new KengineFunctionCallbacks { User = GCHandle.ToIntPtr(_self), Call = &OnCall };
            var texts = new List<IntPtr>();
            IntPtr Utf8(string? text) { if (text is null) return IntPtr.Zero; var at = Marshal.StringToCoTaskMemUTF8(text); texts.Add(at); return at; }
            try
            {
                var arguments = stackalloc KengineFunctionArgument[Math.Max(_parameters.Length, 1)];
                for (var i = 0; i < _parameters.Length; ++i)
                    arguments[i] = new KengineFunctionArgument { Name = (byte*)Utf8(_parameters[i].Name), Type = (byte*)Utf8(FunctionValues.Of(_parameters[i].ParameterType)!.Value.Name),
                                                                 Initial = (byte*)Utf8(FunctionValues.Initial(_parameters[i])) };
                return Native.kengine_function_register(_world.Document, Name, arguments, (nuint)_parameters.Length,
                                                        FunctionValues.Of(_method.ReturnType)!.Value.Name, &callbacks);
            }
            finally
            {
                foreach (var text in texts) Marshal.FreeCoTaskMem(text);
            }
        }

        public void Free()
        {
            if (_self.IsAllocated) _self.Free();
            if (_error != IntPtr.Zero) { Marshal.FreeCoTaskMem(_error); _error = IntPtr.Zero; }
            NativeMemory.Free(_list);
            _list = null;
            _room = 0;
        }

        private byte* Call(double* given, ReadOnlySpan<nuint> lengths, double* result, double** list, nuint* listCount)
        {
            if (_error != IntPtr.Zero) { Marshal.FreeCoTaskMem(_error); _error = IntPtr.Zero; }
            try
            {
                var at = 0;
                for (var i = 0; i < _takes.Length; ++i)
                {
                    _arguments[i] = FunctionValues.From(new ReadOnlySpan<double>(given + at, (int)lengths[i]), _takes[i].Type);
                    at += (int)lengths[i];
                }
                var returned = _invoker!.Invoke(null, _arguments.AsSpan()!);
                if (!_method.ReturnType.IsArray)
                {
                    FunctionValues.Into(returned, new Span<double>(result, _returns));
                    return null;
                }
                // None is a list of nothing.
                var all = returned as Array;
                var count = (all?.Length ?? 0) * _returns;
                if (count > _room || _list is null)
                {
                    _room = Math.Max(count, 16);
                    _list = (double*)NativeMemory.Realloc(_list, (nuint)_room * sizeof(double));
                }
                for (var i = 0; i * _returns < count; ++i) FunctionValues.Into(all!.GetValue(i), new Span<double>(_list + i * _returns, _returns));
                *list = _list;
                *listCount = (nuint)count;
                return null;
            }
            catch (Exception e)
            {
                // Said once, whatever the number of elements: the node says it too, of the first.
                if (!_complained) { _complained = true; Log.Error($"[scripts] {Name} threw: {e}"); }
                _error = Marshal.StringToCoTaskMemUTF8($"it threw {e.GetType().Name}: {e.Message}");
                return (byte*)_error;
            }
        }

        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static byte* OnCall(IntPtr user, double* given, nuint* lengths, nuint count, double* result, double** list, nuint* listCount) =>
            GCHandle.FromIntPtr(user).Target is RegisteredFunction registered
                ? registered.Call(given, new ReadOnlySpan<nuint>(lengths, (int)count), result, list, listCount) : null;
    }

    // ---- one condition, registered -----------------------------------------------------------------------------

    /// <summary>A Conditions class's [Condition(N)] function, as the graph runs it: its components and inputs from JSON.</summary>
    private sealed unsafe class RegisteredCondition
    {
        private readonly World _world;
        private readonly MethodInfo _method;
        private readonly ParameterInfo[] _parameters;
        private readonly int _components;
        private GCHandle _self;
        private bool _complained;

        public string Name { get; }
        /// <summary>Why it cannot be one: what is wrong with how it is written. Null when nothing is.</summary>
        public string? Problem { get; }

        public RegisteredCondition(World world, string name, MethodInfo method, int components)
        {
            _world = world;
            Name = name;
            _method = method;
            _parameters = method.GetParameters();
            _components = components;
            if (method.ReturnType != typeof(bool)) Problem = "a condition returns a bool: whether to keep the entity";
            else if (components < 0 || components > _parameters.Length) Problem = $"[Condition({components})] says {components} components, and it takes {_parameters.Length} arguments";
            else
                for (var i = 0; i < _parameters.Length && Problem is null; ++i)
                {
                    var type = _parameters[i].ParameterType;
                    if (i < components && !ConditionValues.IsComponent(type))
                        Problem = $"'{_parameters[i].Name}' is one of its {components} components, and a {type.Name} is none: an EntityMesh, or a Data class of a script's";
                    else if (i < components && _parameters.Take(i).Any(p => p.ParameterType == type))
                        Problem = $"'{_parameters[i].Name}' is a {type.Name} again: an entity has one of each";
                    else if (i >= components && ConditionValues.PortType(type) is null)
                        Problem = $"its input '{_parameters[i].Name}' is a {type.Name}: an input is a number, a bool, a string, a vector, a MeshLayout, a list of strings, or a component of a script's";
                }
        }

        public bool Register()
        {
            _self = GCHandle.Alloc(this);
            var callbacks = new KengineConditionCallbacks { User = GCHandle.ToIntPtr(_self), Test = &OnTest };
            var texts = new List<IntPtr>();
            IntPtr Utf8(string? text) { if (text is null) return IntPtr.Zero; var at = Marshal.StringToCoTaskMemUTF8(text); texts.Add(at); return at; }
            try
            {
                var components = stackalloc IntPtr[Math.Max(_components, 1)];
                for (var i = 0; i < _components; ++i) components[i] = Utf8(ConditionValues.ComponentName(_parameters[i].ParameterType));
                var count = _parameters.Length - _components;
                var inputs = stackalloc KengineConditionInput[Math.Max(count, 1)];
                for (var i = 0; i < count; ++i)
                {
                    var parameter = _parameters[_components + i];
                    inputs[i] = new KengineConditionInput { Name = (byte*)Utf8(parameter.Name), Type = (byte*)Utf8(ConditionValues.PortType(parameter.ParameterType)),
                                                            Initial = (byte*)Utf8(ConditionValues.Initial(parameter)) };
                }
                return Native.kengine_condition_register(_world.Document, Name, components, (nuint)_components, inputs, (nuint)count, &callbacks);
            }
            finally
            {
                foreach (var text in texts) Marshal.FreeCoTaskMem(text);
            }
        }

        public void Free() { if (_self.IsAllocated) _self.Free(); }

        private bool Test(string components, string inputs)
        {
            using var given = JsonDocument.Parse(components);
            using var values = JsonDocument.Parse(inputs);
            var arguments = new object?[_parameters.Length];
            var c = given.RootElement.ValueKind == JsonValueKind.Array ? given.RootElement.EnumerateArray().ToList() : [];
            var v = values.RootElement.ValueKind == JsonValueKind.Array ? values.RootElement.EnumerateArray().ToList() : [];
            for (var i = 0; i < _parameters.Length; ++i)
            {
                var json = i < _components ? (i < c.Count ? c[i] : default) : (i - _components < v.Count ? v[i - _components] : default);
                arguments[i] = json.ValueKind == JsonValueKind.Undefined ? null : ConditionValues.From(json, _parameters[i].ParameterType);
            }
            return _method.Invoke(null, arguments) is true;
        }

        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static int OnTest(IntPtr user, byte* components, byte* inputs)
        {
            if (GCHandle.FromIntPtr(user).Target is not RegisteredCondition registered) return 0;
            try
            {
                return registered.Test(Native.Text(components) ?? "[]", Native.Text(inputs) ?? "[]") ? 1 : 0;
            }
            catch (Exception e)
            {
                // Said once, not once an entity: and the entity is not kept.
                if (!registered._complained) Log.Error($"[scripts] {registered.Name} threw {(e as TargetInvocationException)?.InnerException?.GetType().Name ?? e.GetType().Name}: {(e as TargetInvocationException)?.InnerException?.Message ?? e.Message}");
                registered._complained = true;
                return 0;
            }
        }
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private void Unload(ScriptContext context)
    {
        foreach (var assembly in context.Assemblies) ScriptLayout.Forget(assembly);
        PreviousContext = new WeakReference(context);
        context.Unload();
    }

    // ---- one script type, registered ---------------------------------------------------------------------------

    /// <summary>A script class as the engine has it: the functions it calls, and the object each entity's calls are made on.</summary>
    private sealed class Registered(World world, Type type, ScriptLayout layout)
    {
        public ScriptLayout Layout { get; } = layout;
        private readonly Dictionary<Entity, Setup> _instances = [];
        private GCHandle _self;
        private uint _component = Native.NoComponent;
        private readonly HashSet<Setup.Hook> _reported = [];
        private readonly bool _generator = typeof(MeshGenerator).IsAssignableFrom(type) || typeof(ImageGenerator).IsAssignableFrom(type);
        private readonly Dictionary<Entity, ulong> _generated = [];      // each entity's fields when its mesh was made of them

        /// <summary>Whether <paramref name="type"/> does something of its own in the hook called <paramref name="name"/>.</summary>
        private static bool Overrides(Type type, string name, params Type[] parameters)
        {
            var method = type.GetMethod(name, BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic, null, parameters, null);
            return method is not null && method.DeclaringType != typeof(Setup) && method.DeclaringType != typeof(Script) && method.DeclaringType != typeof(GraphicsScript);
        }

        /// <summary>Whether <paramref name="type"/> takes <paramref name="piece"/> and has its own <paramref name="name"/> of it, not the piece's own that does nothing.</summary>
        private static bool Does(Type type, Type piece, string name)
        {
            if (!piece.IsAssignableFrom(type)) return false;
            var map = type.GetInterfaceMap(piece);
            for (var i = 0; i < map.InterfaceMethods.Length; ++i)
                if (map.InterfaceMethods[i].Name == name) return map.TargetMethods[i].DeclaringType != piece;
            return false;
        }

        public bool Register()
        {
            _self = GCHandle.Alloc(this);
            // Only what the class does: a hook it leaves as Setup has it — or a piece it does not take — is not called at all — for thousands of entities a
            // frame, a call each into a function that does nothing. Destroyed as well when anything is: it is when an entity's
            // object goes. A script that is only data — fields, and no hook — is called for nothing, and costs nothing a frame.
            var legacy = typeof(Script).IsAssignableFrom(type);
            var callbacks = new KengineScriptCallbacks
            {
                User = GCHandle.ToIntPtr(_self),
                Created = legacy && Overrides(type, "OnCreated") ? &OnCreated : null,
                Enabled = Overrides(type, "OnEnabled") ? &OnEnabled : null,
                Started = Overrides(type, legacy ? "Start" : "Initialize") ? &OnStarted : null,
                // A script as written before its pieces overrides what it does; one now takes the piece.
                FixedUpdate = (legacy ? Overrides(type, "FixedUpdate", typeof(float)) : Does(type, typeof(FixedStep), "FixedUpdate")) ? &OnFixedUpdate : null,
                Update = (legacy ? Overrides(type, "Update", typeof(float)) : Does(type, typeof(PerFrame), "Update")) ? &OnUpdate : null,
                LateUpdate = (legacy ? Overrides(type, "LateUpdate", typeof(float)) : Does(type, typeof(PerFrame), "LateUpdate")) ? &OnLateUpdate : null,
                // A generator is looked at before each frame is drawn too: made again when its fields have changed.
                Prepare = (legacy ? typeof(GraphicsScript).IsAssignableFrom(type) && Overrides(type, "Prepare") : Does(type, typeof(BeforeDraw), "Prepare") || _generator) ? &OnPrepare : null,
                Disabled = Overrides(type, "OnDisabled") ? &OnDisabled : null,
            };
            if (Overrides(type, "OnDestroyed") || callbacks.Created != null || callbacks.Enabled != null || callbacks.Started != null || callbacks.FixedUpdate != null
                || callbacks.Update != null || callbacks.LateUpdate != null || callbacks.Prepare != null || callbacks.Disabled != null)
                callbacks.Destroyed = &OnDestroyed;
            var names = new List<IntPtr>();
            try
            {
                var fields = stackalloc KecsField[Layout.Fields.Count];
                for (var i = 0; i < Layout.Fields.Count; ++i)
                {
                    var field = Layout.Fields[i];
                    var name = Marshal.StringToCoTaskMemUTF8(field.Info.Name);
                    var typeName = Marshal.StringToCoTaskMemUTF8(field.Type);
                    names.Add(name);
                    names.Add(typeName);
                    fields[i] = new KecsField { Name = (byte*)name, Type = (byte*)typeName, Offset = (uint)field.Offset, Size = (uint)field.Size };
                }
                _component = Native.kengine_script_register(world.Document, Layout.Name, (nuint)Layout.Size, (nuint)Layout.Alignment,
                                                            fields, (nuint)Layout.Fields.Count, &callbacks);
            }
            finally
            {
                foreach (var name in names) Marshal.FreeCoTaskMem(name);
            }
            return _component != Native.NoComponent;
        }

        public void Free()
        {
            _instances.Clear();
            if (_self.IsAllocated) _self.Free();
        }

        /// <summary>What it starts over for, and each entity's bytes of it as the script last left them.</summary>
        private ScriptLayout.Field[] Restarting => _restarting ??= Layout.Fields.Where(f => f.Reinitializes).ToArray();
        private ScriptLayout.Field[]? _restarting;
        private readonly Dictionary<Entity, byte[]> _seen = [];

        private byte[] Watched(IntPtr data)
        {
            var bytes = new byte[Restarting.Sum(f => f.Size)];
            var at = 0;
            foreach (var field in Restarting)
            {
                Marshal.Copy(data + field.Offset, bytes, at, field.Size);
                at += field.Size;
            }
            return bytes;
        }

        /// <summary>Something else changed what it starts over for: it goes, and is added again.</summary>
        private void StartOverIfChanged(Entity entity, IntPtr data)
        {
            if (!_seen.TryGetValue(entity, out var last) || last.AsSpan().SequenceEqual(Watched(data))) return;
            foreach (var hook in new[] { Setup.Hook.Disabled, Setup.Hook.Destroyed, Setup.Hook.Created, Setup.Hook.Enabled, Setup.Hook.Started })
            {
                var now = Native.kecs_get(world.Handle, entity, _component);
                if (now is null) return;
                Call(hook, entity, (IntPtr)now, 0f);
            }
        }

        private void Call(Setup.Hook hook, Entity entity, IntPtr data, float time)
        {
            if (Restarting.Length > 0 && hook is Setup.Hook.Update or Setup.Hook.FixedUpdate)
            {
                StartOverIfChanged(entity, data);
                var moved = Native.kecs_get(world.Handle, entity, _component);
                if (moved is null) return;
                data = (IntPtr)moved;
            }
            if (!_instances.TryGetValue(entity, out var script))
            {
                script = (Setup)Activator.CreateInstance(type)!;
                script.Entity = entity;
                script.World = world;
                _instances[entity] = script;
            }
            Layout.Load(script, data);
            try
            {
                script.Call(hook, time);
                if (_generator && hook == Setup.Hook.Prepare) Generate(script, entity, data);
            }
            catch (Exception e)
            {
                // Said once for each kind of call: a script that throws every frame would bury everything else.
                if (_reported.Add(hook)) Log.Error($"[scripts] {Layout.Name}.{hook} threw on {entity}: {e}");
            }
            // What it did may have moved its data, or taken it away: found again before anything is put back.
            if (hook == Setup.Hook.Destroyed) { _instances.Remove(entity); _generated.Remove(entity); _seen.Remove(entity); return; }
            var now = Native.kecs_get(world.Handle, entity, _component);
            if (now is not null)
            {
                Layout.Store(script, (IntPtr)now);
                if (Restarting.Length > 0) _seen[entity] = Watched((IntPtr)now);
            }
            else
            {
                _instances.Remove(entity);
                _seen.Remove(entity);
            }
        }

        /// <summary>
        /// Makes <paramref name="entity"/>'s mesh of the generator's fields as they are, when they are not what it was made of:
        /// named for the script and the fields, so that every entity of the same fields has the same one, made once.
        /// </summary>
        private void Generate(Setup script, Entity entity, IntPtr data)
        {
            var bytes = new ReadOnlySpan<byte>((void*)data, Layout.Size);
            var hash = 14695981039346656037ul;
            foreach (var b in bytes) hash = (hash ^ b) * 1099511628211ul;
            if (_generated.TryGetValue(entity, out var was) && was == hash) return;
            _generated[entity] = hash;
            var name = $"gen/{Layout.Name}/{hash:x16}";
            if (script is MeshGenerator generator)
            {
                if (!world.Generated.TryGetValue(name, out var made))
                {
                    var mesh = new MeshWriter();
                    generator.Initialize(mesh);
                    if (mesh.VertexCount == 0) throw new EngineException($"{Layout.Name} wrote no positions: a mesh is made of where its vertices are");
                    world.Generated[name] = made = world.Meshes.Create(name, mesh.VertexCount, mesh.Attributes, mesh.IndexList, mesh.BufferLayout);
                }
                world.Meshes.Give(entity, made);
            }
            if (script is ImageGenerator painter)
            {
                var picture = name + "/picture";
                if (!world.Generated.TryGetValue(picture, out var made))
                {
                    var image = new ImageWriter();
                    painter.Initialize(image);
                    fixed (byte* texels = image.Texels)
                    {
                        var created = Native.kengine_image_create(world.Document, picture, (uint)image.Width, (uint)image.Height, texels);
                        if (created is null) throw new EngineException(Native.LastError());
                        world.Generated[picture] = made = Native.Text(created);
                    }
                }
                if (!Native.kengine_entity_give_picture(world.Document, entity, painter.Into, made))
                    throw new EngineException($"{Layout.Name} makes its entity's {painter.Into}, and no material of it has a picture so named");
            }
        }

        private static Registered? From(IntPtr user) => GCHandle.FromIntPtr(user).Target as Registered;

        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static void OnCreated(IntPtr user, Entity e, IntPtr data) => From(user)?.Call(Setup.Hook.Created, e, data, 0);
        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static void OnEnabled(IntPtr user, Entity e, IntPtr data) => From(user)?.Call(Setup.Hook.Enabled, e, data, 0);
        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static void OnStarted(IntPtr user, Entity e, IntPtr data) => From(user)?.Call(Setup.Hook.Started, e, data, 0);
        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static void OnFixedUpdate(IntPtr user, Entity e, IntPtr data, float step) => From(user)?.Call(Setup.Hook.FixedUpdate, e, data, step);
        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static void OnUpdate(IntPtr user, Entity e, IntPtr data, float delta) => From(user)?.Call(Setup.Hook.Update, e, data, delta);
        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static void OnLateUpdate(IntPtr user, Entity e, IntPtr data, float delta) => From(user)?.Call(Setup.Hook.LateUpdate, e, data, delta);
        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static void OnPrepare(IntPtr user, Entity e, IntPtr data) => From(user)?.Call(Setup.Hook.Prepare, e, data, 0);
        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static void OnDisabled(IntPtr user, Entity e, IntPtr data) => From(user)?.Call(Setup.Hook.Disabled, e, data, 0);
        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static void OnDestroyed(IntPtr user, Entity e, IntPtr data) => From(user)?.Call(Setup.Hook.Destroyed, e, data, 0);
    }

    // ---- one script that makes resources, registered -----------------------------------------------------------

    /// <summary>
    /// A script class that makes resources, as the engine has it: an object made each time it fills what it makes, given
    /// the Script node's settings, so that nothing one node's were filled with is left over for the next.
    /// </summary>
    private sealed class RegisteredResource(World world, Type type, ScriptLayout layout)
    {
        public ScriptLayout Layout { get; } = layout;
        private GCHandle _self;
        private IntPtr _error;      // why the last fill could not be: the engine reads it before the next

        /// <summary>The fields of what it makes, in the order they are written.</summary>
        private static IEnumerable<FieldInfo> Made(Type type) =>
            type.GetFields(BindingFlags.Public | BindingFlags.Instance).Where(f => typeof(ResourceScript.Resource).IsAssignableFrom(f.FieldType)).OrderBy(f => f.MetadataToken);

        /// <summary>One of a resource type, given nothing: what a field left null makes, as its node type starts one.</summary>
        private static ResourceScript.Resource Blank(Type type) =>
            (ResourceScript.Resource)Activator.CreateInstance(type, type.GetConstructors()[0].GetParameters().Select(_ => (object?)null).ToArray())!;

        /// <summary>What a resource is made with, as JSON: flags given as <c>"eSampled | eStorage"</c> a list of them.</summary>
        private static string Json(ResourceScript.Resource resource)
        {
            static string Text(string text) => System.Text.Json.JsonSerializer.Serialize(text);
            var parts = resource.Settings.Select(s => $"{Text(s.Input)}: {s.Value switch
            {
                string text when text.Contains('|') => $"[{string.Join(", ", text.Split('|', StringSplitOptions.TrimEntries | StringSplitOptions.RemoveEmptyEntries).Select(Text))}]",
                string text => Text(text),
                bool on => on ? "true" : "false",
                IFormattable number => number.ToString(null, System.Globalization.CultureInfo.InvariantCulture),
                var other => Text(other.ToString() ?? ""),
            }}");
            return "{" + string.Join(", ", parts) + "}";
        }

        public bool Register()
        {
            _self = GCHandle.Alloc(this);
            var callbacks = new KengineResourceScriptCallbacks { User = GCHandle.ToIntPtr(_self), Fill = &OnFill };
            var names = new List<IntPtr>();
            IntPtr Utf8(string text) { var at = Marshal.StringToCoTaskMemUTF8(text); names.Add(at); return at; }
            try
            {
                var fields = stackalloc KecsField[Math.Max(Layout.Fields.Count, 1)];
                for (var i = 0; i < Layout.Fields.Count; ++i)
                {
                    var field = Layout.Fields[i];
                    fields[i] = new KecsField { Name = (byte*)Utf8(field.Info.Name), Type = (byte*)Utf8(field.Type), Offset = (uint)field.Offset, Size = (uint)field.Size };
                }
                // What it makes, as an object of it makes them: each as its field's initialiser says.
                var sample = (ResourceScript)Activator.CreateInstance(type)!;
                var made = Made(type).Select(f => (f.Name, Resource: (ResourceScript.Resource?)f.GetValue(sample) ?? Blank(f.FieldType))).ToList();
                var resources = stackalloc KengineScriptResource[Math.Max(made.Count, 1)];
                for (var i = 0; i < made.Count; ++i)
                    resources[i] = new KengineScriptResource { Name = (byte*)Utf8(made[i].Name), Kind = (byte*)Utf8(made[i].Resource.Kind), Settings = (byte*)Utf8(Json(made[i].Resource)) };
                return Native.kengine_resource_script_register(world.Document, Layout.Name, (nuint)Layout.Size, fields, (nuint)Layout.Fields.Count,
                                                               resources, (nuint)made.Count, &callbacks);
            }
            finally
            {
                foreach (var name in names) Marshal.FreeCoTaskMem(name);
            }
        }

        public void Free()
        {
            if (_self.IsAllocated) _self.Free();
            if (_error != IntPtr.Zero) { Marshal.FreeCoTaskMem(_error); _error = IntPtr.Zero; }
        }

        private byte* Fill(KengineContents* contents, nuint count, byte* settings, nuint size)
        {
            if (_error != IntPtr.Zero) { Marshal.FreeCoTaskMem(_error); _error = IntPtr.Zero; }
            var node = count > 0 ? Native.Text(contents[0].Node) : "";
            var filled = new List<ResourceScript.Filled>();
            try
            {
                var script = (ResourceScript)Activator.CreateInstance(type)!;
                script.World = world;
                if ((int)size >= Layout.Size) Layout.Load(script, (IntPtr)settings);
                foreach (var field in Made(type))
                {
                    if (field.GetValue(script) is not ResourceScript.Resource resource)
                    {
                        resource = Blank(field.FieldType);
                        field.SetValue(script, resource);
                    }
                    resource.Name = field.Name;
                }
                // Each of its images and buffers, as it was made, to be written.
                for (nuint i = 0; i < count; ++i)
                {
                    var given = &contents[i];
                    var name = Native.Text(given->Name);
                    if (Made(type).FirstOrDefault(f => f.Name == name)?.GetValue(script) is not ResourceScript.Filled resource) continue;
                    resource.Data = (byte*)given->Bytes;
                    resource.Size = checked((int)given->Size);
                    if (resource is ResourceScript.Image image)
                    {
                        image.Format = Native.Text(given->Format);
                        image.Width = (int)given->ExtentX; image.Height = (int)given->ExtentY; image.Depth = (int)given->ExtentZ;
                        image.Layers = (int)given->Layers; image.TexelBytes = (int)given->TexelBytes;
                    }
                    filled.Add(resource);
                }
                script.InitCore();
                return null;
            }
            catch (Exception e)
            {
                var thrown = e is TargetInvocationException { InnerException: not null } ? e.InnerException! : e;
                Log.Error($"[scripts] {Layout.Name}.Init threw on {node}: {thrown}");
                _error = Marshal.StringToCoTaskMemUTF8($"it threw {thrown.GetType().Name}: {thrown.Message}");
                return (byte*)_error;
            }
            finally
            {
                // What it was given is the engine's again: written to after this, it says so.
                foreach (var resource in filled) { resource.Data = null; resource.Size = 0; }
            }
        }

        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static byte* OnFill(IntPtr user, KengineContents* contents, nuint count, byte* settings, nuint size) =>
            GCHandle.FromIntPtr(user).Target is RegisteredResource registered ? registered.Fill(contents, count, settings, size) : null;
    }

    // ---- one script that is a pass, registered -------------------------------------------------------------

    /// <summary>
    /// A PassScript class as the engine has it: an object of it for each ScriptPass node that names it — made, given its
    /// inputs and initialized as the node is built, recorded each frame, let go when the node is built again or goes.
    /// </summary>
    private sealed unsafe class RegisteredPass
    {
        public ScriptLayout Layout { get; }
        private readonly World _world;
        private readonly Type _type;
        private readonly List<(FieldInfo Field, bool Output, bool Writes)> _ports;
        private readonly System.Collections.Concurrent.ConcurrentDictionary<ulong, PassScript> _objects = new();
        private readonly System.Collections.Concurrent.ConcurrentDictionary<ulong, IntPtr> _said = new();
        private readonly System.Collections.Concurrent.ConcurrentDictionary<ulong, string> _complained = new();
        private ulong _nextObject = 1;
        private IntPtr _initializeSaid;
        private GCHandle _self;

        private static readonly HashSet<string> PortTypes =
            ["Image", "Buffer", "ImageView", "BufferView", "Sampler", "Framebuffer", "Mesh", "Shader", "AccelerationStructure", "ComputePipeline", "GraphicsPipeline", "RayTracingPipeline"];

        /// <summary>Why one cannot be: a port of a type Koral's interface does not name, an output that is not a resource.</summary>
        public string? Problem { get; }

        public RegisteredPass(World world, Type type, ScriptLayout layout)
        {
            _world = world;
            _type = type;
            Layout = layout;
            var fields = new List<FieldInfo>();
            for (var t = type; t is not null && t != typeof(PassScript); t = t.BaseType)
                fields.InsertRange(0, t.GetFields(BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.DeclaredOnly).OrderBy(f => f.MetadataToken));
            _ports = [];
            foreach (var field in fields)
            {
                var input = field.GetCustomAttribute<NodeInputAttribute>();
                var output = field.GetCustomAttribute<NodeOutputAttribute>();
                if (output is not null && !typeof(Koral.Resource).IsAssignableFrom(field.FieldType))
                    Problem ??= $"{field.Name} is a [NodeOutput] of {field.FieldType.Name}: what a pass gives is one of Koral's resources";
                if ((input is null && output is null) || !typeof(Koral.Resource).IsAssignableFrom(field.FieldType)) continue;
                if (!PortTypes.Contains(field.FieldType.Name)) Problem ??= $"{field.Name} is a {field.FieldType.Name}: a port is one of {string.Join(", ", PortTypes)}";
                _ports.Add((field, output is not null, input?.Writes == true && output is null));
            }
        }

        public bool Register()
        {
            _self = GCHandle.Alloc(this);
            var callbacks = new KenginePassScriptCallbacks { User = GCHandle.ToIntPtr(_self), Initialize = &OnInitialize, Prepare = &OnPrepare, Record = &OnRecord, Release = &OnRelease };
            var names = new List<IntPtr>();
            IntPtr Utf8(string text) { var at = Marshal.StringToCoTaskMemUTF8(text); names.Add(at); return at; }
            try
            {
                var fields = stackalloc KecsField[Math.Max(Layout.Fields.Count, 1)];
                for (var i = 0; i < Layout.Fields.Count; ++i)
                {
                    var field = Layout.Fields[i];
                    fields[i] = new KecsField { Name = (byte*)Utf8(field.Info.Name), Type = (byte*)Utf8(field.Type), Offset = (uint)field.Offset, Size = (uint)field.Size };
                }
                var ports = stackalloc KenginePassPort[Math.Max(_ports.Count, 1)];
                for (var i = 0; i < _ports.Count; ++i)
                    ports[i] = new KenginePassPort
                    {
                        Name = (byte*)Utf8(_ports[i].Field.Name), Type = (byte*)Utf8(_ports[i].Field.FieldType.Name),
                        Output = _ports[i].Output ? (byte)1 : (byte)0, Writes = _ports[i].Writes ? (byte)1 : (byte)0,
                    };
                return Native.kengine_pass_script_register(_world.Document, Layout.Name, (nuint)Layout.Size, fields, (nuint)Layout.Fields.Count, ports, (nuint)_ports.Count, &callbacks);
            }
            finally
            {
                foreach (var name in names) Marshal.FreeCoTaskMem(name);
            }
        }

        public void Free()
        {
            foreach (var id in _objects.Keys.ToList()) Release(id);
            if (_self.IsAllocated) _self.Free();
            if (_initializeSaid != IntPtr.Zero) { Marshal.FreeCoTaskMem(_initializeSaid); _initializeSaid = IntPtr.Zero; }
        }

        private static string Why(Exception e) => $"it threw {(e is TargetInvocationException { InnerException: { } inner } ? inner : e).GetType().Name}: " +
                                                  (e is TargetInvocationException { InnerException: { } i } ? i : e).Message;

        private byte* Say(ulong id, string what, Exception e)
        {
            var text = Why(e);
            if (!_complained.TryGetValue(id, out var was) || was != text)
            {
                _complained[id] = text;
                Log.Error($"[scripts] {Layout.Name}.{what} threw: {(e is TargetInvocationException { InnerException: { } inner } ? inner : e)}");
            }
            var said = Marshal.StringToCoTaskMemUTF8(text);
            if (_said.TryGetValue(id, out var old)) Marshal.FreeCoTaskMem(old);
            _said[id] = said;
            return (byte*)said;
        }

        private byte* Initialize(IntPtr* given, nuint count, byte* settings, nuint size, IntPtr* made, nuint madeCount, ulong* objectOut)
        {
            if (_initializeSaid != IntPtr.Zero) { Marshal.FreeCoTaskMem(_initializeSaid); _initializeSaid = IntPtr.Zero; }
            PassScript script;
            try { script = (PassScript)Activator.CreateInstance(_type)!; }
            catch (Exception e) { _initializeSaid = Marshal.StringToCoTaskMemUTF8("making one " + Why(e)); return (byte*)_initializeSaid; }
            script.World = _world;
            try
            {
                var i = 0;
                foreach (var port in _ports.Where(p => !p.Output))
                {
                    var handle = (nuint)i < count ? given[i] : IntPtr.Zero;
                    ++i;
                    var resource = handle == IntPtr.Zero ? null : Koral.Resource.Wrap<Koral.Resource>(handle);
                    if (resource is not null && !port.Field.FieldType.IsInstanceOfType(resource))
                    {
                        resource.Dispose();
                        throw new ArgumentException($"'{port.Field.Name}' is a {port.Field.FieldType.Name}, and is wired a {resource.GetType().Name}");
                    }
                    port.Field.SetValue(script, resource);
                }
                if ((int)size >= Layout.Size) Layout.Load(script, (IntPtr)settings);
                script.InitializeCore();
                var j = 0;
                foreach (var port in _ports.Where(p => p.Output))
                {
                    if ((nuint)j >= madeCount) break;
                    made[j++] = Koral.Resource.HandleOf(port.Field.GetValue(script) as Koral.Resource);
                }
                var id = _nextObject++;
                _objects[id] = script;
                *objectOut = id;
                return null;
            }
            catch (Exception e)
            {
                LetGo(script);
                Log.Error($"[scripts] {Layout.Name}.Initialize threw: {(e is TargetInvocationException { InnerException: { } inner } ? inner : e)}");
                _initializeSaid = Marshal.StringToCoTaskMemUTF8(Why(e));
                return (byte*)_initializeSaid;
            }
        }

        private void Prepare(ulong id, byte* settings, nuint size)
        {
            if (!_objects.TryGetValue(id, out var script)) return;
            try
            {
                if ((int)size >= Layout.Size) Layout.Load(script, (IntPtr)settings);
                script.PrepareCore();
            }
            catch (Exception e) { Say(id, "Prepare", e); }
        }

        private byte* Record(ulong id, IntPtr commands)
        {
            if (!_objects.TryGetValue(id, out var script)) return null;
            try
            {
                script.RecordCore(new CommandBuffer(commands));
                _complained.TryRemove(id, out _);
                return null;
            }
            catch (Exception e) { return Say(id, "Record", e); }
        }

        private void Release(ulong id)
        {
            if (!_objects.TryRemove(id, out var script)) return;
            LetGo(script);
            if (_said.TryRemove(id, out var said)) Marshal.FreeCoTaskMem(said);
            _complained.TryRemove(id, out _);
        }

        /// <summary>Its Destroy, then every Koral resource it holds disposed: what it made, and the handles of what it was given.</summary>
        private void LetGo(PassScript script)
        {
            try { script.DestroyCore(); } catch (Exception e) { Log.Error($"[scripts] {Layout.Name}.Destroy threw: {e}"); }
            for (var t = _type; t is not null && t != typeof(PassScript); t = t.BaseType)
                foreach (var field in t.GetFields(BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.DeclaredOnly))
                    if (typeof(Koral.Resource).IsAssignableFrom(field.FieldType))
                        try { (field.GetValue(script) as Koral.Resource)?.Dispose(); } catch { /* let go of what can be */ }
        }

        private static RegisteredPass? Of(IntPtr user) => GCHandle.FromIntPtr(user).Target as RegisteredPass;

        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static byte* OnInitialize(IntPtr user, IntPtr* inputs, nuint count, byte* settings, nuint size, IntPtr* outputs, nuint outputCount, ulong* objectOut) =>
            Of(user) is { } pass ? pass.Initialize(inputs, count, settings, size, outputs, outputCount, objectOut) : null;
        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static void OnPrepare(IntPtr user, ulong id, byte* settings, nuint size) => Of(user)?.Prepare(id, settings, size);
        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static byte* OnRecord(IntPtr user, ulong id, IntPtr commands) => Of(user) is { } pass ? pass.Record(id, commands) : null;
        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static void OnRelease(IntPtr user, ulong id) => Of(user)?.Release(id);
    }

    // ---- building ----------------------------------------------------------------------------------------------

    private sealed class ScriptBuildException(IReadOnlyList<string> errors) : Exception("the scripts did not compile")
    {
        public IReadOnlyList<string> Errors { get; } = errors;
    }

    /// <summary>A build's own load context: collectible, so the code of a build that was replaced can go.</summary>
    private sealed class ScriptContext(string name) : AssemblyLoadContext(name, isCollectible: true)
    {
        // Koral and the engine are the application's own, never copies: a Script here is the Script there.
        protected override Assembly? Load(AssemblyName assemblyName) => null;
    }

    private static readonly string[] GlobalUsings =
        ["System", "System.Collections.Generic", "System.Linq", "System.Numerics", "Koral", "Koral.Engine"];

    /// <summary>The project's scripts, and the engine's package's: the Camera, the lights and the Sky every project has.</summary>
    private IEnumerable<string> SourceFiles()
    {
        var package = Path.Combine(Native.PackageDirectory(), "scripts");
        static List<string> SourcesIn(string folder) => !System.IO.Directory.Exists(folder) ? [] :
            System.IO.Directory.EnumerateFiles(folder, "*.cs", SearchOption.AllDirectories)
                .Where(f => !f.Contains($"{Path.DirectorySeparatorChar}bin{Path.DirectorySeparatorChar}") && !f.Contains($"{Path.DirectorySeparatorChar}obj{Path.DirectorySeparatorChar}"))
                .Order(StringComparer.Ordinal).ToList();
        // The project's, and its modules': what a module has is the project's too.
        var modules = (Native.Text(Native.kengine_module_scripts(_world.Document)) ?? "").Split('\n', StringSplitOptions.RemoveEmptyEntries);
        var own = SourcesIn(Directory).Concat(modules.SelectMany(SourcesIn)).ToList();
        if (own.Count == 0 || !System.IO.Directory.Exists(package)) return own;     // no scripts: nothing to run, the package's data being the engine's already
        return System.IO.Directory.EnumerateFiles(package, "*.cs").Order(StringComparer.Ordinal).Concat(own);
    }

    private string Snapshot()
    {
        var text = new StringBuilder();
        foreach (var file in SourceFiles())
        {
            var info = new FileInfo(file);
            text.Append(file).Append('|').Append(info.LastWriteTimeUtc.Ticks).Append('|').Append(info.Length).Append('\n');
        }
        return text.ToString();
    }

    /// <summary>The scripts' sources, parsed: the usings every script has first, then each file.</summary>
    private (List<SyntaxTree> Trees, List<EmbeddedText> Embedded) Parse()
    {
        var parse = new CSharpParseOptions(LanguageVersion.Latest);
        var trees = new List<SyntaxTree>
        {
            CSharpSyntaxTree.ParseText(string.Concat(GlobalUsings.Select(u => $"global using {u};\n"))
                // Both namespaces have one of each: Koral's are the ones a script means.
                + "global using Buffer = Koral.Buffer;\nglobal using Quat = Koral.Quat;\n", parse, "GlobalUsings.g.cs", Encoding.UTF8),
        };
        var embedded = new List<EmbeddedText>();
        foreach (var file in SourceFiles())
        {
            var bytes = File.ReadAllBytes(file);
            var text = SourceText.From(bytes, bytes.Length, Encoding.UTF8, canBeEmbedded: true);
            trees.Add(CSharpSyntaxTree.ParseText(text, parse, file));
            embedded.Add(EmbeddedText.FromSource(file, text));
        }
        return (trees, embedded);
    }

    private (ScriptContext, List<Type>, Running?) Build()
    {
        var generation = _generation + 1;
        var (trees, embedded) = Parse();
        var context = new ScriptContext($"Koral.Engine.Scripts.{generation}");
        if (trees.Count == 1) return (context, [], null);     // no scripts: nothing to run, and nothing wrong

        var compilation = CSharpCompilation.Create($"Koral.Engine.Scripts.{generation}", trees, References(),
            new CSharpCompilationOptions(OutputKind.DynamicallyLinkedLibrary, nullableContextOptions: NullableContextOptions.Enable,
                                         optimizationLevel: OptimizationLevel.Debug, allowUnsafe: true));
        using var pe = new MemoryStream();
        using var pdb = new MemoryStream();
        var result = compilation.Emit(pe, pdb, embeddedTexts: embedded, options: new EmitOptions(debugInformationFormat: DebugInformationFormat.PortablePdb));
        if (!result.Success)
        {
            context.Unload();
            throw new ScriptBuildException(result.Diagnostics.Where(d => d.Severity == DiagnosticSeverity.Error).Select(d => d.ToString()).ToList());
        }
        pe.Position = 0;
        pdb.Position = 0;
        var assembly = context.LoadFromStream(pe, pdb);
        var types = assembly.GetExportedTypes()
            .Where(t => t.IsClass && !t.IsAbstract && (((t.IsSubclassOf(typeof(Setup)) || t.IsSubclassOf(typeof(ResourceScript)) || t.IsSubclassOf(typeof(PassScript))) && t.GetConstructor(Type.EmptyTypes) is not null)
                                                       || t.IsSubclassOf(typeof(Conditions)) || t.IsSubclassOf(typeof(GraphFunctions))))
            .OrderBy(t => t.FullName, StringComparer.Ordinal)
            .ToList();
        return (context, types, MetadataUpdater.IsSupported ? Running.Of(compilation, assembly, pe.ToArray()) : null);
    }

    // ---- an edit applied in place ------------------------------------------------------------------------------

    /// <summary>The build that runs, as an edit to it is made from: its compilation, and what the runtime has of it.</summary>
    private sealed class Running
    {
        public required CSharpCompilation Compilation;
        public required Assembly Assembly;
        public required EmitBaseline Baseline;
        /// <summary>How many types, functions, fields, properties and events the build has: an edit that adds one is not made in place.</summary>
        public required Dictionary<TableIndex, int> Rows;

        public static Running Of(CSharpCompilation compilation, Assembly assembly, byte[] image)
        {
            var pe = new PEReader(ImmutableArray.Create(image));
            var metadata = pe.GetMetadataReader();
            return new Running
            {
                Compilation = compilation,
                Assembly = assembly,
                Baseline = EmitBaseline.CreateInitialBaseline(compilation, ModuleMetadata.CreateFromImage(image), _ => default,
                    method => metadata.GetMethodDefinition(method).RelativeVirtualAddress is var at and not 0 ? pe.GetMethodBody(at).LocalSignature : default,
                    hasPortableDebugInformation: true),
                Rows = Grown.ToDictionary(t => t, metadata.GetTableRowCount),
            };
        }

        public static readonly TableIndex[] Grown = [TableIndex.TypeDef, TableIndex.MethodDef, TableIndex.Field, TableIndex.Property, TableIndex.Event];
    }

    /// <summary>
    /// Applies the edit made to the scripts to the code that runs, when it changes bodies only. False, changing nothing,
    /// when it is not one to make so: the scripts are then loaded again, as for any edit.
    /// </summary>
    private bool ApplyInPlace()
    {
        if (_running is not { } running) return false;
        var (trees, _) = Parse();
        var before = running.Compilation.SyntaxTrees.ToDictionary(t => t.FilePath);
        if (trees.Count != before.Count || trees.Any(t => !before.ContainsKey(t.FilePath))) return false;     // a file added, or gone

        var changed = trees.Select(t => (Old: before[t.FilePath], New: t)).Where(p => !p.Old.GetText().ContentEquals(p.New.GetText())).ToList();
        if (changed.Count == 0) return false;     // loaded again as asked
        var compilation = running.Compilation;
        foreach (var (old, now) in changed) compilation = compilation.ReplaceSyntaxTree(old, now);

        var edits = new List<SemanticEdit>();
        var names = new List<string>();
        foreach (var (old, now) in changed)
        {
            var (oldBodies, newBodies) = (Bodies(old.GetRoot()), Bodies(now.GetRoot()));
            if (Shape(old.GetRoot(), oldBodies) != Shape(now.GetRoot(), newBodies)) return false;     // more than bodies changed
            var (oldModel, newModel) = (running.Compilation.GetSemanticModel(old), compilation.GetSemanticModel(now));
            foreach (var (o, n) in oldBodies.Zip(newBodies))
            {
                if (Tokens(o.Body) == Tokens(n.Body)) continue;
                if (Function(oldModel, o.Member) is not { } was || Function(newModel, n.Member) is not { } @is) return false;
                edits.Add(new SemanticEdit(SemanticEditKind.Update, was, @is));
                names.Add($"{@is.ContainingType.Name}.{(@is.AssociatedSymbol ?? @is).Name}");
            }
        }
        if (edits.Count == 0) return false;     // what changed was outside the bodies after all (a comment): loaded again

        using var metadata = new MemoryStream();
        using var il = new MemoryStream();
        using var pdb = new MemoryStream();
        var result = compilation.EmitDifference(running.Baseline, edits, _ => false, metadata, il, pdb, CancellationToken.None);
        if (!result.Success) return false;     // what does not compile is said by the load that follows
        if (Adds(metadata.ToArray(), running.Rows)) return false;
        try
        {
            MetadataUpdater.ApplyUpdate(running.Assembly, metadata.ToArray(), il.ToArray(), pdb.ToArray());
        }
        catch (Exception e) when (e is InvalidOperationException or NotSupportedException)
        {
            Log.Info($"[scripts] the edit could not be made in place ({e.Message}): loading them again");
            return false;
        }
        running.Compilation = compilation;
        running.Baseline = result.Baseline!;
        ++Edits;
        Errors = [];
        Log.Info($"[scripts] changed in place: {string.Join(", ", names.Distinct())}");
        return true;
    }

    /// <summary>
    /// The functions of a file whose bodies an edit may change in place, in order: methods, operators, accessors, and
    /// properties of one expression. A constructor's is not one: the objects it made are kept, and would not be made by it.
    /// </summary>
    private static List<(CSharpSyntaxNode Member, CSharpSyntaxNode Body)> Bodies(SyntaxNode root)
    {
        var bodies = new List<(CSharpSyntaxNode, CSharpSyntaxNode)>();
        foreach (var node in root.DescendantNodes())
        {
            CSharpSyntaxNode? body = node switch
            {
                MethodDeclarationSyntax m => (CSharpSyntaxNode?)m.Body ?? m.ExpressionBody,
                OperatorDeclarationSyntax o => (CSharpSyntaxNode?)o.Body ?? o.ExpressionBody,
                ConversionOperatorDeclarationSyntax c => (CSharpSyntaxNode?)c.Body ?? c.ExpressionBody,
                AccessorDeclarationSyntax a => (CSharpSyntaxNode?)a.Body ?? a.ExpressionBody,
                PropertyDeclarationSyntax p => p.ExpressionBody,
                IndexerDeclarationSyntax i => i.ExpressionBody,
                _ => null,
            };
            if (body is not null) bodies.Add(((CSharpSyntaxNode)node, body));
        }
        return bodies;
    }

    /// <summary>A file with its functions' bodies left out: the same for two, only bodies differ between them.</summary>
    private static string Shape(SyntaxNode root, List<(CSharpSyntaxNode Member, CSharpSyntaxNode Body)> bodies)
    {
        var text = new StringBuilder();
        var next = 0;
        foreach (var token in root.DescendantTokens())
        {
            while (next < bodies.Count && bodies[next].Body.Span.End <= token.SpanStart) ++next;
            if (next < bodies.Count && bodies[next].Body.Span.Contains(token.Span)) continue;
            text.Append(token.Text).Append('\u0001');
        }
        return text.ToString();
    }

    private static string Tokens(SyntaxNode node) => string.Join('\u0001', node.DescendantTokens().Select(t => t.Text));

    private static IMethodSymbol? Function(SemanticModel model, CSharpSyntaxNode member) => member switch
    {
        MethodDeclarationSyntax m => model.GetDeclaredSymbol(m),
        OperatorDeclarationSyntax o => model.GetDeclaredSymbol(o),
        ConversionOperatorDeclarationSyntax c => model.GetDeclaredSymbol(c),
        AccessorDeclarationSyntax a => model.GetDeclaredSymbol(a),
        PropertyDeclarationSyntax p => model.GetDeclaredSymbol(p)?.GetMethod,
        IndexerDeclarationSyntax i => model.GetDeclaredSymbol(i)?.GetMethod,
        _ => null,
    };

    /// <summary>Whether an edit adds a type, a function, a field, a property or an event: what .NET cannot add to code that can be unloaded.</summary>
    private static bool Adds(byte[] delta, Dictionary<TableIndex, int> rows)
    {
        using var provider = MetadataReaderProvider.FromMetadataImage(ImmutableArray.Create(delta));
        var reader = provider.GetMetadataReader();
        foreach (var handle in reader.GetEditAndContinueMapEntries())
        {
            if (MetadataTokens.TryGetTableIndex(handle.Kind, out var table) && rows.TryGetValue(table, out var count)
                && MetadataTokens.GetRowNumber(handle) > count) return true;
        }
        return false;
    }

    private static List<MetadataReference>? s_references;

    /// <summary>Everything the application itself runs on: the platform's assemblies, Koral's, and this one.</summary>
    private static List<MetadataReference> References()
    {
        if (s_references is not null) return s_references;
        var paths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        if (AppContext.GetData("TRUSTED_PLATFORM_ASSEMBLIES") is string trusted)
            foreach (var path in trusted.Split(Path.PathSeparator, StringSplitOptions.RemoveEmptyEntries)) paths.Add(path);
        paths.Add(typeof(Scene).Assembly.Location);
        paths.Add(typeof(Koral.UI.Ui).Assembly.Location);
        paths.Add(typeof(Script).Assembly.Location);
        return s_references = paths.Where(File.Exists).Select(p => (MetadataReference)MetadataReference.CreateFromFile(p)).ToList();
    }
}

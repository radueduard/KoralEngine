// What a script shows over the game: an interface of koral-ui's widgets (Koral.UI), drawn wherever the game is seen — the
// player's window, the editor's Game panel — and given that place's keys and mouse. While the pointer is over it,
// Input.InterfaceWantsMouse says so, and a script that steers by the mouse leaves it be.

using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Koral.UI;

namespace Koral.Engine;

/// <summary>
/// An interface shown over the game (<see cref="World.SetContent"/>): dispose it — in a script's <c>OnDestroyed</c> — to
/// take it away; scripts loaded again take it away too, and show it again themselves. Its <see cref="Ui"/> is the interface itself: its theme, and what it says of the pointer and keyboard.
/// </summary>
public sealed unsafe class GameInterface : IDisposable
{
    private readonly World _world;
    private bool _closed;

    internal GameInterface(World world, Widget content, Theme? theme, float scale)
    {
        _world = world;
        Ui = new Ui(content, theme, scale);
        Native.kengine_interface_show(world.Document, Ui.Handle, &Compose, IntPtr.Zero);
        world.Shown.Add(this);
    }

    /// <summary>The interface itself.</summary>
    public Ui Ui { get; }

    /// <summary>Whether the pointer is over it, or one of its widgets is being dragged: what a script that steers by the mouse leaves be.</summary>
    public bool WantsPointer => !_closed && Ui.WantsPointer;

    /// <summary>Shows <paramref name="content"/> in place of what it showed. What has the same type and place keeps its state.</summary>
    public void SetContent(Widget content) { if (!_closed) Ui.SetRoot(content); }

    public void Dispose()
    {
        if (_closed) return;
        _closed = true;
        _world.Shown.Remove(this);
        // Shown no more before it goes: nothing reaches it after.
        Native.kengine_interface_hide(_world.Document, Ui.Handle);
        Ui.Dispose();
    }

    // A widget says itself when it is to be built again (SetState): there is nothing to compose before a frame.
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void Compose(IntPtr user) { }
}

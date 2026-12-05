using System;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows.Forms;

// Reads a joystick / wheel / button box through winmm, so the VR page can map one of its buttons to
// "recentre the view". Works for DirectInput devices (wheels, button boxes), which XInput ignores.
static class Joystick
{
    [StructLayout(LayoutKind.Sequential)]
    struct JOYINFOEX
    {
        public int dwSize, dwFlags;
        public int dwXpos, dwYpos, dwZpos, dwRpos, dwUpos, dwVpos;
        public int dwButtons, dwButtonNumber, dwPOV;
        public int dwReserved1, dwReserved2;
    }

    [DllImport("winmm.dll")]
    static extern int joyGetPosEx(int id, ref JOYINFOEX info);
    [DllImport("winmm.dll")]
    static extern int joyGetNumDevs();

    const int JOY_RETURNALL = 0x000000FF;

    public static int Devices()
    {
        return Math.Max(0, joyGetNumDevs());
    }

    public static int Buttons(int id)
    {
        var info = new JOYINFOEX
        {
            dwSize = Marshal.SizeOf(typeof(JOYINFOEX)),
            dwFlags = JOY_RETURNALL,
        };
        if (joyGetPosEx(id, ref info) != 0) return 0;
        return info.dwButtons;
    }

    /// Waits up to `seconds` for a button press on any connected device and reports (device, mask).
    /// (-1, 0) when nothing was pressed.
    public static void Capture(IWin32Window owner, int seconds, Action<int, int> mapped)
    {
        var deadline = DateTime.UtcNow.AddSeconds(seconds);
        int count = Math.Max(1, joyGetNumDevs());
        // Ignore buttons that are already held when the capture starts.
        var was = new int[count];
        for (int id = 0; id < count; id++) was[id] = Buttons(id);
        while (DateTime.UtcNow < deadline)
        {
            Application.DoEvents();
            for (int id = 0; id < count; id++)
            {
                int now = Buttons(id);
                int fresh = now & ~was[id];
                if (fresh != 0)
                {
                    mapped(id, fresh);
                    return;
                }
                was[id] = now;
            }
            Thread.Sleep(40);
        }
        mapped(-1, 0);
    }
}

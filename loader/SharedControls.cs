// FEAT-RT-062: the controller settings GT Sport and GT7 share. The bindings and the deadzones were
// one file for both already (user\input_config\default.ini, Bindings); the HD rumble, adaptive
// trigger and keyboard-player settings were in each game's own config (user\custom_configs\
// <serial>.json, Input). They now live beside the bindings in user\input_config\controller.json, in
// the same {"Input": {...}} shape, so a change made on either game's Controls page is the other
// game's too. The renderer reads that file first and each game's config for a key it does not have
// (ryty_input_bridge.cpp), so a folder whose settings were never moved keeps working, and a renderer
// from before FEAT-RT-062 still finds the old per-game values (they are left where they were).
//
// Still per game, on purpose: the wheel (<serial>.ryty-wheel.ini, Wheel), Input.controller_ports and
// General.player_names (written by the game too, from its in-game Controllers window), and
// Input.background_controller_input (a GT7 default).
//
// FeelTest plays one effect on the DualSense through tools\ryty-feel-test.exe, which uses the
// renderer's own effect code, so a test feels the same as on track (FEAT-GTS-280's window, moved
// onto the Controls page).
// SPDX-License-Identifier: GPL-2.0-only

using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;
using System.Web.Script.Serialization;

namespace RyGT
{
    static class SharedControls
    {
        /// One feel setting: its key (in the config and ryty-feel-test's argument name), its label on
        /// the Controls page, and the effect its test plays (null: none).
        public class Item
        {
            public string Key, Label, Test;
            public Item(string key, string label, string test) { Key = key; Label = label; Test = test; }
        }

        /// The HD rumble on the controller's body (renderer: Input::Feel, telemetry_haptics).
        public static readonly Item[] Rumble =
        {
            new Item("haptics_strength", "Overall", null),
            new Item("haptics_engine", "Engine", "engine"),
            new Item("haptics_road", "Road and kerbs", "road"),
            new Item("haptics_slip", "Wheel lock and spin", "slip"),
            new Item("haptics_shift", "Gear changes", "shift"),
            new Item("haptics_limiter", "Rev limiter", "limiter"),
            new Item("haptics_impact", "Crashes and hits", "impact"),
        };

        /// The adaptive triggers (renderer: Input::Feel, trigger_feedback).
        public static readonly Item[] Triggers =
        {
            new Item("trigger_strength", "Overall", null),
            new Item("trigger_brake", "Brake (L2)", "brake"),
            new Item("trigger_throttle", "Accelerator (R2)", "throttle"),
            new Item("trigger_dynamic", "Follows the car", "brake"),
            new Item("trigger_lock", "ABS vibration (L2)", "lock"),
            new Item("trigger_spin", "Spin vibration (R2)", "spin"),
        };

        /// Every key kept in the shared file (all in its Input object).
        public static readonly string[] Keys =
            Triggers.Concat(Rumble).Select(item => item.Key).Concat(new[] { "keyboard_player" }).ToArray();

        public const string Section = "Input";

        public static string PathOf(string root)
        {
            return Path.Combine(root, "user", "input_config", "controller.json");
        }

        static Dictionary<string, object> Load(string path)
        {
            if (!File.Exists(path)) return new Dictionary<string, object>();
            var parsed = new JavaScriptSerializer().DeserializeObject(File.ReadAllText(path)) as Dictionary<string, object>;
            return parsed ?? new Dictionary<string, object>();
        }

        static Dictionary<string, object> InputOf(Dictionary<string, object> config, bool create)
        {
            object found;
            var input = config.TryGetValue(Section, out found) ? found as Dictionary<string, object> : null;
            if (input == null && create) { input = new Dictionary<string, object>(); config[Section] = input; }
            return input;
        }

        static void Save(string path, Dictionary<string, object> config)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(path));
            File.WriteAllText(path, new JavaScriptSerializer().Serialize(config), new UTF8Encoding(false));
        }

        /// A whole-number setting from the shared file, or `fallback`.
        public static int ReadInt(string root, string key, int fallback)
        {
            try
            {
                var input = InputOf(Load(PathOf(root)), false);
                object value;
                if (input != null && input.TryGetValue(key, out value) && value is int) return (int)value;
            }
            catch { }
            return fallback;
        }

        /// Saves one setting to the shared file, keeping everything else in it.
        public static void Write(string root, string key, object value)
        {
            string path = PathOf(root);
            var config = Load(path);
            InputOf(config, true)[key] = value;
            Save(path, config);
        }

        /// Moves the games' own controller settings into the shared file, once per key: a key the
        /// shared file already has is never overwritten. When both games have a key, `first`'s value
        /// is taken (the launcher passes the game picked last: it keeps its feel), else the other's.
        /// The games' configs are left as they are. Returns a line for the setup log per key taken.
        public static List<string> Migrate(string root, GameInfo first, GameInfo second)
        {
            var notes = new List<string>();
            string path = PathOf(root);
            Dictionary<string, object> shared;
            try { shared = Load(path); }
            catch (Exception e)
            {
                notes.Add("FEAT-RT-062: could not read " + path + " (" + e.Message + "); controller settings not moved.");
                return notes;
            }
            var have = InputOf(shared, false);
            var sources = new List<KeyValuePair<GameInfo, Dictionary<string, object>>>();
            foreach (var game in new[] { first, second })
            {
                if (game == null) continue;
                try
                {
                    string configPath = game.ConfigPath(root);
                    if (!File.Exists(configPath)) continue;
                    var parsed = new JavaScriptSerializer().DeserializeObject(File.ReadAllText(configPath)) as Dictionary<string, object>;
                    var input = parsed == null ? null : InputOf(parsed, false);
                    if (input != null) sources.Add(new KeyValuePair<GameInfo, Dictionary<string, object>>(game, input));
                }
                catch (Exception e)
                {
                    notes.Add("FEAT-RT-062: could not read " + game.Short + "'s config (" + e.Message + "); its controller settings were not moved.");
                }
            }
            bool changed = false;
            foreach (string key in Keys)
            {
                object value;
                if (have != null && have.ContainsKey(key)) continue;
                foreach (var source in sources)
                {
                    if (!source.Value.TryGetValue(key, out value) || !(value is int)) continue;
                    InputOf(shared, true)[key] = value;
                    have = InputOf(shared, false);
                    changed = true;
                    notes.Add("FEAT-RT-062: controller setting " + key + " = " + value + " taken from " + source.Key.Short +
                              "'s config into user\\input_config\\controller.json (shared by both games).");
                    break;
                }
            }
            if (!changed) return notes;
            try { Save(path, shared); }
            catch (Exception e)
            {
                notes.Clear();
                notes.Add("FEAT-RT-062: could not write " + path + " (" + e.Message + "); controller settings not moved.");
            }
            return notes;
        }
    }


    /// Plays one feel effect on the DualSense with tools\ryty-feel-test.exe and the given settings.
    /// Lines from the helper ("phase: ...", "error: ...") and null when it exits go to `line`, on the
    /// helper's thread.
    class FeelTest : IDisposable
    {
        readonly string helperPath;
        Process process;

        public FeelTest(string root)
        {
            helperPath = Path.Combine(root, "tools", "ryty-feel-test.exe");
            if (!File.Exists(helperPath)) helperPath = Path.Combine(root, "ryty-feel-test.exe");
        }

        public bool Available { get { return File.Exists(helperPath); } }

        public void Start(string effect, IEnumerable<KeyValuePair<string, int>> settings, Action<string> line)
        {
            Stop();
            var arguments = effect + " " + string.Join(" ", settings.Select(pair => pair.Key + "=" + pair.Value).ToArray());
            var info = new ProcessStartInfo(helperPath, arguments)
            {
                // A line on its input stops it early and releases the triggers (Stop).
                UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardInput = true, CreateNoWindow = true
            };
            var started = new Process { StartInfo = info, EnableRaisingEvents = true };
            started.OutputDataReceived += (sender, e) => { if (e.Data != null) line(e.Data); };
            started.Exited += delegate { line(null); };
            started.Start();
            started.BeginOutputReadLine();
            process = started;
        }

        public void Stop()
        {
            var running = process;
            process = null;
            if (running == null) return;
            // Asked to stop, it releases the triggers and fades the rumble; killed, the last trigger
            // effect would stay on the controller.
            try
            {
                if (!running.HasExited)
                {
                    running.StandardInput.WriteLine("stop");
                    running.StandardInput.Close();
                    if (!running.WaitForExit(1500)) running.Kill();
                }
            }
            catch { try { if (!running.HasExited) running.Kill(); } catch { } }
            running.Dispose();
        }

        public void Dispose() { Stop(); }
    }
}

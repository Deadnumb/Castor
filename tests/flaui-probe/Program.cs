using System.Text.Json;
using FlaUI.Core;
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Definitions;
using FlaUI.UIA3;

static class Program
{
    static int Main(string[] args)
    {
        if (args.Length == 0)
        {
            WriteJson(new { ok = false, error = "usage: FlaUIProbe <inspect|assert|click> --pid <pid> [--name <name>] [--out <file>]" });
            return 1;
        }

        string cmd = args[0].ToLowerInvariant();
        int pid = 0;
        string? name = null;
        string? outFile = null;

        for (int i = 1; i < args.Length; i++)
        {
            if (args[i] == "--pid" && i + 1 < args.Length && int.TryParse(args[i + 1], out int p)) { pid = p; i++; }
            else if (args[i] == "--name" && i + 1 < args.Length) { name = args[i + 1]; i++; }
            else if (args[i] == "--out" && i + 1 < args.Length) { outFile = args[i + 1]; i++; }
        }

        if (pid <= 0)
        {
            WriteJson(new { ok = false, error = "missing valid --pid" });
            return 1;
        }

        try
        {
            using var app = Application.Attach(pid);
            using var automation = new UIA3Automation();
            var win = app.GetMainWindow(automation, TimeSpan.FromSeconds(5));
            if (win == null)
            {
                WriteJson(new { ok = false, pid, error = "main UIA window not found for pid" });
                return 1;
            }

            if (cmd == "inspect")
            {
                var elements = new List<object>();
                Walk(win, elements, 0, 12);
                var rect = win.BoundingRectangle;
                var payload = new
                {
                    ok = true,
                    channel = "FlaUI.UIA3",
                    pid,
                    title = win.Title ?? "",
                    hwnd = win.Properties.NativeWindowHandle.ValueOrDefault.ToInt64(),
                    bounds = new { x = (int)rect.X, y = (int)rect.Y, w = (int)rect.Width, h = (int)rect.Height },
                    elementCount = elements.Count,
                    elements
                };
                string json = JsonSerializer.Serialize(payload, new JsonSerializerOptions { WriteIndented = true });
                if (!string.IsNullOrWhiteSpace(outFile))
                {
                    Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(outFile))!);
                    File.WriteAllText(outFile, json);
                }
                Console.WriteLine(JsonSerializer.Serialize(new
                {
                    ok = true,
                    channel = "FlaUI.UIA3",
                    pid,
                    title = win.Title ?? "",
                    bounds = payload.bounds,
                    elementCount = elements.Count,
                    outFile = outFile ?? ""
                }));
                return 0;
            }

            if (cmd == "assert" || cmd == "click")
            {
                if (string.IsNullOrWhiteSpace(name))
                {
                    WriteJson(new { ok = false, error = "missing --name" });
                    return 1;
                }
                var target = FindByName(win, name);
                if (target == null)
                {
                    WriteJson(new { ok = false, channel = "FlaUI.UIA3", pid, name, error = "element not found in OS UIA tree" });
                    return 1;
                }
                var r = target.BoundingRectangle;
                bool visible = r.Width > 0 && r.Height > 0 && !target.IsOffscreen;
                if (cmd == "click")
                {
                    if (target.Patterns.Invoke.IsSupported)
                    {
                        target.Patterns.Invoke.Pattern.Invoke();
                    }
                    else
                    {
                        target.Click();
                    }
                }
                WriteJson(new
                {
                    ok = true,
                    channel = "FlaUI.UIA3",
                    action = cmd,
                    pid,
                    name = target.Name ?? "",
                    controlType = target.ControlType.ToString(),
                    offscreen = target.IsOffscreen,
                    visible,
                    bounds = new { x = (int)r.X, y = (int)r.Y, w = (int)r.Width, h = (int)r.Height }
                });
                return 0;
            }

            WriteJson(new { ok = false, error = $"unknown command: {cmd}" });
            return 1;
        }
        catch (Exception ex)
        {
            WriteJson(new { ok = false, channel = "FlaUI.UIA3", pid, error = ex.Message });
            return 1;
        }
    }

    static void Walk(AutomationElement el, List<object> list, int depth, int maxDepth)
    {
        if (depth > maxDepth || list.Count >= 400) return;
        try
        {
            string n = el.Name ?? "";
            string aid = el.AutomationId ?? "";
            string ct = el.ControlType.ToString();
            var r = el.BoundingRectangle;
            if (!string.IsNullOrEmpty(n) || !string.IsNullOrEmpty(aid))
            {
                list.Add(new
                {
                    name = n,
                    automationId = aid,
                    controlType = ct,
                    offscreen = el.IsOffscreen,
                    x = (int)r.X,
                    y = (int)r.Y,
                    w = (int)r.Width,
                    h = (int)r.Height
                });
            }
            foreach (var child in el.FindAllChildren())
            {
                Walk(child, list, depth + 1, maxDepth);
            }
        }
        catch
        {
            // Ignore transient UIA nodes
        }
    }

    static AutomationElement? FindByName(AutomationElement root, string name)
    {
        var all = root.FindAllDescendants();
        foreach (var el in all)
        {
            try
            {
                if (string.Equals(el.Name, name, StringComparison.OrdinalIgnoreCase) ||
                    string.Equals(el.AutomationId, name, StringComparison.OrdinalIgnoreCase))
                {
                    return el;
                }
            }
            catch { }
        }
        return null;
    }

    static void WriteJson(object obj)
    {
        Console.WriteLine(JsonSerializer.Serialize(obj));
    }
}

// The Mac app: a window around the page that "quasivol serve" provides.
import Cocoa
import UniformTypeIdentifiers
import WebKit

final class App: NSObject, NSApplicationDelegate, NSWindowDelegate, WKNavigationDelegate, WKUIDelegate, WKScriptMessageHandlerWithReply {
    var window: NSWindow!
    var web: WKWebView!
    let engine = Process(), input = Pipe(), output = Pipe()
    var address: URL?
    var ready = false, waiting: [String] = []

    func applicationDidFinishLaunching(_ note: Notification) {
        makeMenu()
        let settings = WKWebViewConfiguration()
        settings.userContentController.addScriptMessageHandler(self, contentWorld: .page, name: "quasivol")
        web = WKWebView(frame: .zero, configuration: settings)
        web.navigationDelegate = self
        web.uiDelegate = self
        web.underPageBackgroundColor = .black
        window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 1440, height: 900), styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
        window.title = "QuasiVol Studio"
        window.minSize = NSSize(width: 420, height: 420)
        window.appearance = NSAppearance(named: .darkAqua)
        window.backgroundColor = NSColor(srgbRed: 0, green: 0, blue: 0, alpha: 1)
        window.titlebarAppearsTransparent = true
        window.collectionBehavior = .fullScreenPrimary
        window.contentView = web
        window.delegate = self
        window.tabbingMode = .disallowed
        window.center()
        // Remembers where the window was and how large.
        window.setFrameAutosaveName("main")
        window.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
        start()
    }

    func start() {
        engine.executableURL = Bundle.main.bundleURL.appendingPathComponent("Contents/MacOS/quasivol")
        // It ends by itself when this pipe closes, even if the app crashes.
        engine.arguments = ["serve", "--app"]
        engine.standardInput = input
        engine.standardOutput = output
        engine.terminationHandler = { [weak self] _ in DispatchQueue.main.async { self?.engineEnded() } }
        output.fileHandleForReading.readabilityHandler = { [weak self] h in
            guard let text = String(data: h.availableData, encoding: .utf8), !text.isEmpty else { h.readabilityHandler = nil; return }
            guard let line = text.split(separator: "\n").first(where: { $0.hasPrefix("http://127.0.0.1:") }), let url = URL(string: String(line)) else { return }
            DispatchQueue.main.async {
                self?.address = url
                self?.web.load(URLRequest(url: url))
            }
        }
        do { try engine.run() } catch { fail("The program could not be started: \(error.localizedDescription)") }
    }
    var quitting = false
    func engineEnded() {
        if !quitting { fail("The calculation program has stopped. Unsaved work is offered again at the next start.") }
    }
    func fail(_ text: String) {
        let a = NSAlert()
        a.alertStyle = .critical
        a.messageText = "QuasiVol Studio has to close"
        a.informativeText = text
        a.runModal()
        quitting = true
        NSApp.terminate(nil)
    }

    // Only the app's own page is shown here; links open in the browser.
    func webView(_ v: WKWebView, decidePolicyFor action: WKNavigationAction, decisionHandler: @escaping (WKNavigationActionPolicy) -> Void) {
        guard let url = action.request.url else { return decisionHandler(.cancel) }
        if url.host == address?.host && url.port == address?.port || url.scheme == "about" || url.scheme == "blob" { return decisionHandler(.allow) }
        if url.scheme == "https" { NSWorkspace.shared.open(url) }
        decisionHandler(.cancel)
    }
    func webView(_ v: WKWebView, didFinish navigation: WKNavigation!) {
        ready = true
        // The page is loaded, but may still be starting.
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.8) { [self] in
            waiting.forEach(openInPage)
            waiting = []
        }
    }
    // Keys go to the page right away, also after coming back from another app.
    func windowDidBecomeKey(_ n: Notification) { if window.firstResponder === window { window.makeFirstResponder(web) } }
    func webViewWebContentProcessDidTerminate(_ v: WKWebView) {
        if let a = address { v.load(URLRequest(url: a)) }
    }

    // File windows for the page.
    func userContentController(_ c: WKUserContentController, didReceive message: WKScriptMessage, replyHandler: @escaping (Any?, String?) -> Void) {
        guard let m = message.body as? [String: Any], message.frameInfo.securityOrigin.host == "127.0.0.1" else { return replyHandler(nil, "Not allowed") }
        if m["mode"] as? String == "zoom" {
            web.pageZoom = min(max(m["value"] as? Double ?? 1, 0.5), 3)
            return replyHandler(["path": ""], nil)
        }
        // To make room for work without a window, which opens the app again.
        if m["mode"] as? String == "close" {
            replyHandler(["path": ""], nil)
            return NSApp.terminate(nil)
        }
        // The dot in the close button, as in other Mac apps, and the name in the Window menu and the Dock.
        if m["mode"] as? String == "project" {
            let path = m["path"] as? String ?? ""
            window.isDocumentEdited = m["changed"] as? Bool ?? false
            window.title = "\(m["name"] as? String ?? "Untitled") – QuasiVol Studio"
            window.representedURL = path.isEmpty ? nil : URL(fileURLWithPath: path)
            return replyHandler(["path": ""], nil)
        }
        let mode = m["mode"] as? String ?? "open", title = m["title"] as? String ?? "", start = (m["start"] as? String).flatMap { $0.isEmpty ? nil : URL(fileURLWithPath: $0) }
        let types = (m["types"] as? [String] ?? []).compactMap { $0 == "app" ? UTType.applicationBundle : UTType(filenameExtension: $0) }
        // Always the large window with all folders. By itself the one for saving opens as a small one, with only the recent folders.
        for k in ["Save", "Open"] { for s in ["", "2"] { UserDefaults.standard.set(true, forKey: "NSNavPanelExpandedStateFor\(k)Mode\(s)") } }
        let panel: NSSavePanel
        if mode == "save" {
            panel = NSSavePanel()
            panel.nameFieldStringValue = m["name"] as? String ?? ""
        } else {
            let open = NSOpenPanel()
            open.canChooseDirectories = mode == "folder"
            open.canChooseFiles = mode != "folder"
            open.canCreateDirectories = true
            panel = open
        }
        if !types.isEmpty && mode != "folder" { panel.allowedContentTypes = types }
        panel.message = title
        panel.directoryURL = start
        panel.beginSheetModal(for: window) { r in replyHandler(["path": r == .OK ? panel.url?.path ?? "" : ""], nil) }
    }

    func application(_ a: NSApplication, open urls: [URL]) {
        for u in urls.prefix(1) { ready && waiting.isEmpty ? openInPage(u.path) : waiting.append(u.path) }
    }
    func openInPage(_ path: String) {
        web.callAsyncJavaScript("for (let i = 0; i < 100 && !document.body.classList.contains('ready'); i++) await new Promise(r => setTimeout(r, 50)); await window.quasivol.open(path)", arguments: ["path": path], in: nil, in: .page)
    }

    func windowShouldClose(_ sender: NSWindow) -> Bool {
        NSApp.terminate(nil)
        return false
    }
    func applicationShouldTerminate(_ a: NSApplication) -> NSApplication.TerminateReply {
        if quitting || !ready { stop(); return .terminateNow }
        web.callAsyncJavaScript("return window.quasivol ? await window.quasivol.mayClose() : true", arguments: [:], in: nil, in: .page) { [self] result in
            var yes = true
            if case .success(let v) = result, let b = v as? Bool { yes = b }
            if yes { stop() }
            a.reply(toApplicationShouldTerminate: yes)
        }
        return .terminateLater
    }
    @objc func settings() { web.evaluateJavaScript("window.quasivol?.settings()") }
    func stop() {
        quitting = true
        try? input.fileHandleForWriting.close()
        let end = Date().addingTimeInterval(8)
        while engine.isRunning && Date() < end { usleep(20_000) }
        if engine.isRunning { engine.terminate() }
    }

    func makeMenu() {
        let bar = NSMenu()
        func add(_ title: String, _ items: [(String, Selector?, String)]) -> NSMenu {
            let m = NSMenu(title: title), top = NSMenuItem()
            for i in items { i.0 == "-" ? m.addItem(.separator()) : { m.addItem(withTitle: i.0, action: i.1, keyEquivalent: i.2) }() }
            top.submenu = m
            bar.addItem(top)
            return m
        }
        // Everything else, undo included, is in the page's own menus, with the usual keys.
        _ = add("QuasiVol Studio", [("About QuasiVol Studio", #selector(NSApplication.orderFrontStandardAboutPanel(_:)), ""), ("-", nil, ""), ("Settings…", #selector(settings), ","), ("-", nil, ""), ("Hide QuasiVol Studio", #selector(NSApplication.hide(_:)), "h"), ("-", nil, ""), ("Quit QuasiVol Studio", #selector(NSApplication.terminate(_:)), "q")])
        _ = add("Edit", [("Cut", #selector(NSText.cut(_:)), "x"), ("Copy", #selector(NSText.copy(_:)), "c"), ("Paste", #selector(NSText.paste(_:)), "v"), ("Select All", #selector(NSText.selectAll(_:)), "a")])
        NSApp.windowsMenu = add("Window", [("Minimize", #selector(NSWindow.performMiniaturize(_:)), "m"), ("Zoom", #selector(NSWindow.performZoom(_:)), ""), ("Enter Full Screen", #selector(NSWindow.toggleFullScreen(_:)), ""), ("Close", #selector(NSWindow.performClose(_:)), "w")])
        NSApp.mainMenu = bar
    }
}

let app = NSApplication.shared, delegate = App()
app.delegate = delegate
app.setActivationPolicy(.regular)
app.run()

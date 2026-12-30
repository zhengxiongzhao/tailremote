import AppKit

private final class FocusTextField: NSTextField {
    var onFocusChange: ((Bool) -> Void)?

    override func becomeFirstResponder() -> Bool {
        let ok = super.becomeFirstResponder()
        if ok { onFocusChange?(true) }
        return ok
    }

    override func textDidEndEditing(_ notification: Notification) {
        super.textDidEndEditing(notification)
        onFocusChange?(false)
    }
}

private final class ConnectInputBox: NSView {
    private let field: NSTextField
    private let bg = ThemedView(style: .fill(.labelColor, lightAlpha: 0.04, darkAlpha: 0.05)) { view, isDark in
        view.layer?.borderColor = NSColor.labelColor.withAlphaComponent(isDark ? 0.16 : 0.14).cgColor
    }

    init(field: NSTextField) {
        self.field = field
        super.init(frame: .zero)
        translatesAutoresizingMaskIntoConstraints = false
        bg.layer?.cornerRadius = 9
        bg.layer?.cornerCurve = .continuous
        bg.layer?.borderWidth = 1
        addSubview(bg)
        bg.pinEdges(to: self)
        addSubview(field)
        NSLayoutConstraint.activate([
            heightAnchor.constraint(equalToConstant: 34),
            field.leadingAnchor.constraint(equalTo: leadingAnchor, constant: 10),
            field.trailingAnchor.constraint(equalTo: trailingAnchor, constant: -10),
            field.centerYAnchor.constraint(equalTo: centerYAnchor)
        ])
    }

    required init?(coder: NSCoder) { fatalError() }

    override func hitTest(_ point: NSPoint) -> NSView? {
        guard frame.contains(point) else { return nil }
        let hit = super.hitTest(point)
        return (hit === self || hit === bg) ? field : hit
    }
}

// MARK: - HubViewController

@MainActor
final class HubViewController: NSViewController {
    let model: HubViewModel
    private let onDesiredHeight: ((CGFloat) -> Void)?

    let rootView = ThemedView(
        frame: NSRect(x: 0, y: 0, width: HubTheme.windowWidth, height: HubTheme.initialHeight),
        translatesMask: true,
        style: .windowBackground
    )

    // Titlebar controls
    let titlebarTabsContainer = ThemedView(style: .fill(.labelColor, alpha: 0.06))
    var tailscaleTabBtn: ShareTabButton!
    var directTabBtn: ShareTabButton!
    var publicTabBtn: ShareTabButton!
    let statusPill = ThemedView(pill: true)
    private let statusDot = HubTheme.makeDot(size: 7, color: .systemGreen)
    let statusLabel = HubTheme.makeLabel("", size: 12, weight: .semibold)

    // Scroll & body
    private let scrollView = NSScrollView()
    private let documentView = ThemedView(flipped: true)
    private let bodyStack = HubTheme.makeStack(orientation: .vertical, alignment: .width, spacing: 18)

    // Share section
    private let shareTitleLabel = HubTheme.makeLabel("", size: 12, weight: .semibold, color: .secondaryLabelColor)
    var permissionsBanner: PermissionsBanner!
    let shareCard = HubTheme.makeCard(cornerRadius: 14, hasShadow: true)
    let tailscaleCard = TailscaleShareCard()
    let directCard = DirectShareCard()
    let publicCard = PublicShareCard()

    private let viewerSection = HubTheme.makeStack(orientation: .vertical, alignment: .width, spacing: 9)
    private let viewerCard = HubTheme.makeCard(cornerRadius: 14, hasShadow: true)
    private let viewerTitle = HubTheme.makeLabel("", size: 12, weight: .semibold, color: .secondaryLabelColor)
    private let hostSection = HubTheme.makeStack(orientation: .vertical, alignment: .width, spacing: 9)
    let hostCard = HubTheme.makeCard(cornerRadius: 14, hasShadow: true)
    private let hostTitle = HubTheme.makeLabel("", size: 12, weight: .semibold, color: .secondaryLabelColor)
    let hostIDField = NSTextField()
    private let hostPasswordInput = FocusTextField()
    var hostPasswordField: NSTextField { hostPasswordInput }
    let hostCopyButton = ModernButton(variant: .secondary, compact: false)
    private var lastSyncedHostPassword: String?
    private var hostPasswordFocused = false
    let remoteID = NSTextField()
    let accessPassword = NSSecureTextField()
    let pasteButton = ModernButton(variant: .secondary, compact: true)
    private let pasteHintLabel = HubTheme.makeLabel("", size: 12, color: .secondaryLabelColor)
    private let refreshPublic = ModernButton(variant: .secondary, compact: true)
    private var peerRequest: Task<Void, Never>?
    let connectButton = ModernButton(variant: .primary, compact: false)
    private let viewerError = HubTheme.makeLabel("", size: 12, color: .systemOrange)
    var readClipboard: () -> String? = { NSPasteboard.general.string(forType: .string) }
    var fetchPublicPeers: (PublicServerConfig) async throws -> [PublicPeer] = { try await PublicViewer.shared.peers($0) }
    var authenticate: (URL, String, String) async throws -> URL = { try await PublicViewer.shared.login($0, id: $1, password: $2) }
    var openLogin: (URL) -> Bool = { NSWorkspace.shared.open($0) }
    private let devicesSection = HubTheme.makeStack(orientation: .vertical, alignment: .width, spacing: 9)

    // Devices section
    private let devicesTitleLabel = HubTheme.makeLabel("", size: 12, weight: .semibold, color: .secondaryLabelColor)
    private let devicesSpinner = NSProgressIndicator()
    let emptyCard = HubTheme.makeCard(cornerRadius: 14, hasShadow: false)
    private let emptyIconView = NSImageView()
    private let emptyTitleLabel = HubTheme.makeLabel("", size: 14, weight: .semibold, singleLine: true)
    private let emptySubtitleLabel = HubTheme.makeLabel("", size: 12.5, color: .secondaryLabelColor, singleLine: false)
    private let emptyAICopyButton = ModernButton(variant: .secondary, compact: true, title: AppLanguage.shared.t("ai.copy"))
    let peersCard = HubTheme.makeCard(cornerRadius: 14, hasShadow: true)
    private let peersStack = HubTheme.makeStack(orientation: .vertical, alignment: .width, spacing: 0)

    // Footer
    private let footerBar = ThemedView(style: .footerBar)
    private let footerUpdateBox = NSView()
    private(set) var currentFooterUpdateView: NSView?
    private var lastFooterUpdaterState: AppUpdater.State?
    private var lastFooterLanguageCode: String?
    private var lastFooterAppVersion: String?
    private let displayErrorLabel = HubTheme.makeLabel("", size: 12, color: .systemRed)
    let remoteUnlockCheckbox = NSButton(checkboxWithTitle: "", target: nil, action: nil)
    let launchAtLoginCheckbox = NSButton(checkboxWithTitle: "", target: nil, action: nil)

    private var observers: [NSObjectProtocol] = []
    private var peerRowsByID: [String: PeerRow] = [:]
    private var renderedPeerIDs: [String] = []
    private var renderedState: HubState?

    init(model: HubViewModel, onDesiredHeight: ((CGFloat) -> Void)? = nil) {
        self.model = model
        self.onDesiredHeight = onDesiredHeight
        super.init(nibName: nil, bundle: nil)
    }

    required convenience init?(coder: NSCoder) { fatalError() }

    deinit {
        for observer in observers {
            NotificationCenter.default.removeObserver(observer)
        }
    }

    override func loadView() {
        self.view = rootView
    }

    override func viewDidLoad() {
        super.viewDidLoad()
        buildHierarchy()
        bindCallbacks()
        render(model.makeState(), force: true)
    }

    private func buildHierarchy() {
        rootView.onRefreshShortcut = { [weak self] in
            guard let self else { return }
            if renderedState?.shareTab == .publicServer { refreshPublicPeers() }
            else { model.refreshPeers() }
        }

        // 1. Titlebar (44 pt total: 8 pt top padding + 36 pt bar)
        let titlebarContainer = NSView()
        titlebarContainer.translatesAutoresizingMaskIntoConstraints = false
        let titlebarBar = NSView()
        titlebarBar.translatesAutoresizingMaskIntoConstraints = false
        titlebarContainer.addSubview(titlebarBar)
        rootView.addSubview(titlebarContainer)

        tailscaleTabBtn = ShareTabButton(title: "Tailscale") { [weak self] in self?.model.shareTab = .tailscale }
        directTabBtn = ShareTabButton(title: "LAN / VPN") { [weak self] in self?.model.shareTab = .direct }
        publicTabBtn = ShareTabButton(title: AppLanguage.shared.t("public.tab")) { [weak self] in self?.model.shareTab = .publicServer }
        titlebarTabsContainer.layer?.cornerRadius = 8
        titlebarTabsContainer.layer?.cornerCurve = .continuous
        let tabsStack = HubTheme.makeStack([tailscaleTabBtn.control, directTabBtn.control, publicTabBtn.control], orientation: .horizontal, alignment: .centerY, spacing: 2)
        titlebarTabsContainer.addSubview(tabsStack)
        tabsStack.pinEdges(to: titlebarTabsContainer, inset: 2)

        // Status pill
        let statusStack = HubTheme.makeStack([statusDot, statusLabel], orientation: .horizontal, alignment: .centerY, spacing: 6)
        statusPill.addSubview(statusStack)
        statusStack.pinEdges(to: statusPill, horizontal: 10, vertical: 5)

        titlebarBar.addSubview(titlebarTabsContainer)
        titlebarBar.addSubview(statusPill)

        let centerTabs = titlebarTabsContainer.centerXAnchor.constraint(equalTo: titlebarBar.centerXAnchor)
        centerTabs.priority = .defaultHigh
        NSLayoutConstraint.activate([
            titlebarContainer.topAnchor.constraint(equalTo: rootView.topAnchor),
            titlebarContainer.leadingAnchor.constraint(equalTo: rootView.leadingAnchor),
            titlebarContainer.trailingAnchor.constraint(equalTo: rootView.trailingAnchor),
            titlebarContainer.heightAnchor.constraint(equalToConstant: HubTheme.titlebarHeight),

            titlebarBar.topAnchor.constraint(equalTo: titlebarContainer.topAnchor, constant: 6),
            titlebarBar.leadingAnchor.constraint(equalTo: titlebarContainer.leadingAnchor),
            titlebarBar.trailingAnchor.constraint(equalTo: titlebarContainer.trailingAnchor),
            titlebarBar.heightAnchor.constraint(equalToConstant: 36),

            centerTabs,
            titlebarTabsContainer.leadingAnchor.constraint(greaterThanOrEqualTo: titlebarBar.leadingAnchor, constant: 76),
            titlebarTabsContainer.centerYAnchor.constraint(equalTo: titlebarBar.centerYAnchor),

            statusPill.leadingAnchor.constraint(greaterThanOrEqualTo: titlebarTabsContainer.trailingAnchor, constant: 8),
            statusPill.trailingAnchor.constraint(equalTo: titlebarBar.trailingAnchor, constant: -13),
            statusPill.centerYAnchor.constraint(equalTo: titlebarBar.centerYAnchor)
        ])

        // 2. ScrollView & Body
        scrollView.translatesAutoresizingMaskIntoConstraints = false
        scrollView.drawsBackground = false
        scrollView.hasVerticalScroller = true
        scrollView.hasHorizontalScroller = false
        scrollView.autohidesScrollers = true
        scrollView.borderType = .noBorder
        scrollView.scrollerStyle = .overlay
        rootView.addSubview(scrollView)

        scrollView.documentView = documentView
        documentView.addSubview(bodyStack)
        documentView.widthAnchor.constraint(equalTo: scrollView.contentView.widthAnchor).isActive = true
        bodyStack.pinEdges(to: documentView, top: 10, leading: 18, bottom: 18, trailing: 18)

        for field in [remoteID, accessPassword] {
            field.translatesAutoresizingMaskIntoConstraints = false
            field.isBordered = false
            field.drawsBackground = false
            field.focusRingType = .none
            field.font = NSFont.systemFont(ofSize: 13, weight: .medium)
            field.cell?.usesSingleLineMode = true
            field.cell?.isScrollable = true
            field.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
            field.target = self
            field.action = #selector(connectRemote)
            (field.cell as? NSTextFieldCell)?.sendsActionOnEndEditing = false
        }
        for field in [hostIDField, hostPasswordField] {
            field.translatesAutoresizingMaskIntoConstraints = false
            field.isBordered = false
            field.drawsBackground = false
            field.focusRingType = .none
            field.font = NSFont.systemFont(ofSize: 13, weight: .medium)
            field.cell?.usesSingleLineMode = true
            field.cell?.isScrollable = true
            field.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        }
        hostIDField.font = NSFont.monospacedDigitSystemFont(ofSize: 13, weight: .semibold)
        hostIDField.isEditable = false
        hostIDField.isSelectable = true
        hostIDField.alignment = .left
        hostIDField.lineBreakMode = .byTruncatingMiddle
        hostIDField.setContentHuggingPriority(.defaultLow, for: .horizontal)
        hostIDField.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        hostPasswordField.delegate = self
        hostPasswordField.target = self
        hostPasswordField.action = #selector(commitHostPasswordAction(_:))
        (hostPasswordField.cell as? NSTextFieldCell)?.sendsActionOnEndEditing = false
        hostPasswordInput.onFocusChange = { [weak self] focused in
            guard let self else { return }
            self.hostPasswordFocused = focused
            self.updateHostActionButton()
        }
        hostCopyButton.onClick = { [weak self] in
            guard let self else { return }
            if self.isEditingHostPassword {
                self.commitHostPassword()
                self.hostPasswordFocused = false
                self.view.window?.makeFirstResponder(nil)
                self.updateHostActionButton()
            } else {
                self.model.copyPublicInfo()
            }
        }
        let hostIconBadge = IconBadge(
            size: 34,
            cornerRadius: 9,
            symbol: HostController.localDeviceType == "desktop" ? "desktopcomputer" : "laptopcomputer",
            symbolSize: 15,
            symbolWeight: .medium,
            tone: .accent
        )
        let hostIDTag = ThemedView(style: .fill(.labelColor, lightAlpha: 0.06, darkAlpha: 0.08))
        hostIDTag.layer?.cornerRadius = 6
        hostIDTag.layer?.cornerCurve = .continuous
        let hostIDTagLabel = HubTheme.makeLabel("ID", size: 10.5, weight: .semibold, color: .secondaryLabelColor)
        hostIDTagLabel.setContentHuggingPriority(.required, for: .horizontal)
        hostIDTagLabel.setContentCompressionResistancePriority(.required, for: .horizontal)
        hostIDTag.addSubview(hostIDTagLabel)
        hostIDTagLabel.pinEdges(to: hostIDTag, horizontal: 6, vertical: 3)
        let hostIdentity = HubTheme.makeStack([hostIconBadge.view, hostIDTag, hostIDField], orientation: .horizontal, alignment: .centerY, spacing: 8)
        hostIdentity.setCustomSpacing(6, after: hostIDTag)
        let hostPasswordBox = ConnectInputBox(field: hostPasswordField)
        let hostRow = HubTheme.makeStack([hostIdentity, hostPasswordBox, hostCopyButton], orientation: .horizontal, alignment: .centerY, spacing: 6)
        hostCard.addSubview(hostRow)
        hostRow.pinEdges(to: hostCard, horizontal: 14, vertical: 12)
        hostSection.addArrangedSubview(hostTitle)
        hostSection.addArrangedSubview(hostCard)
        bodyStack.addArrangedSubview(hostSection)

        connectButton.onClick = { [weak self] in self?.connectRemote() }
        pasteButton.onClick = { [weak self] in self?.pasteRemoteInfo() }
        viewerError.isHidden = true
        refreshPublic.onClick = { [weak self] in self?.refreshPublicPeers() }
        let remoteIDBox = ConnectInputBox(field: remoteID)
        let accessPasswordBox = ConnectInputBox(field: accessPassword)
        let row = HubTheme.makeStack([remoteIDBox, accessPasswordBox, connectButton], orientation: .horizontal, alignment: .centerY, spacing: 6)
        remoteIDBox.widthAnchor.constraint(equalTo: accessPasswordBox.widthAnchor).isActive = true
        pasteHintLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        let pasteRow = HubTheme.makeStack([pasteHintLabel, HubTheme.makeSpacer(minWidth: 8, priority: .init(1)), pasteButton], orientation: .horizontal, alignment: .centerY, spacing: 8)
        let viewer = HubTheme.makeStack([row, viewerError, pasteRow], orientation: .vertical, alignment: .width, spacing: 8)
        viewerCard.addSubview(viewer)
        viewer.pinEdges(to: viewerCard, horizontal: 14, vertical: 12)
        viewerSection.addArrangedSubview(viewerTitle)
        viewerSection.addArrangedSubview(viewerCard)
        bodyStack.addArrangedSubview(viewerSection)
        hostIdentity.widthAnchor.constraint(equalTo: remoteIDBox.widthAnchor).isActive = true
        hostPasswordBox.widthAnchor.constraint(equalTo: accessPasswordBox.widthAnchor).isActive = true
        hostCopyButton.widthAnchor.constraint(equalTo: connectButton.widthAnchor).isActive = true
        pasteButton.widthAnchor.constraint(equalTo: connectButton.widthAnchor).isActive = true

        // Share section
        permissionsBanner = PermissionsBanner { [weak self] kind in self?.model.requestPermission(kind) }
        let shareCardContent = HubTheme.makeStack([tailscaleCard.view, directCard.view, publicCard.view], orientation: .vertical, alignment: .width, spacing: 0)
        shareCard.addSubview(shareCardContent)
        shareCardContent.pinEdges(to: shareCard, inset: 16)

        let shareSection = HubTheme.makeStack([shareTitleLabel, permissionsBanner.view, shareCard], orientation: .vertical, alignment: .width, spacing: 9)

        // Devices section
        devicesSpinner.style = .spinning
        devicesSpinner.controlSize = .mini
        devicesSpinner.translatesAutoresizingMaskIntoConstraints = false
        devicesSpinner.isHidden = true
        devicesTitleLabel.setContentHuggingPriority(.required, for: .horizontal)

        let devicesHeader = HubTheme.makeStack([devicesTitleLabel, devicesSpinner, HubTheme.makeSpacer(priority: .init(1)), refreshPublic], orientation: .horizontal, alignment: .centerY, spacing: 6)

        emptyIconView.translatesAutoresizingMaskIntoConstraints = false
        emptyIconView.contentTintColor = .secondaryLabelColor
        emptyIconView.setContentHuggingPriority(.required, for: .horizontal)
        emptyIconView.setContentCompressionResistancePriority(.required, for: .horizontal)
        emptyTitleLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        emptySubtitleLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        emptySubtitleLabel.preferredMaxLayoutWidth = 380
        emptyAICopyButton.isHidden = true
        emptyAICopyButton.onClick = { [weak self] in self?.model.copyTroubleshootingForAI(.discovery) }
        let emptyTextStack = HubTheme.makeStack([emptyTitleLabel, emptySubtitleLabel, emptyAICopyButton], orientation: .vertical, alignment: .leading, spacing: 6)
        let emptyRow = HubTheme.makeStack([emptyIconView, emptyTextStack], orientation: .horizontal, alignment: .centerY, spacing: 14)
        emptyCard.addSubview(emptyRow)
        emptyRow.pinEdges(to: emptyCard, inset: 16)

        peersCard.addSubview(peersStack)
        peersStack.pinEdges(to: peersCard)

        [devicesHeader, emptyCard, peersCard].forEach { devicesSection.addArrangedSubview($0) }
        bodyStack.addArrangedSubview(devicesSection)
        bodyStack.addArrangedSubview(shareSection)

        // 3. Footer Divider & Footer Bar
        let footerDivider = HubTheme.makeDivider(alpha: 0.5)
        rootView.addSubview(footerDivider)
        rootView.addSubview(footerBar)

        footerUpdateBox.translatesAutoresizingMaskIntoConstraints = false
        footerUpdateBox.setContentHuggingPriority(.required, for: .horizontal)
        footerUpdateBox.setContentCompressionResistancePriority(.init(490), for: .horizontal)
        footerUpdateBox.pinSize(height: 24)

        displayErrorLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)

        for (cb, action) in [(remoteUnlockCheckbox, #selector(toggleRemoteUnlock(_:))), (launchAtLoginCheckbox, #selector(toggleLaunchAtLogin(_:)))] {
            cb.target = self
            cb.action = action
            cb.translatesAutoresizingMaskIntoConstraints = false
            cb.lineBreakMode = .byTruncatingTail
            cb.setContentHuggingPriority(.required, for: .horizontal)
            cb.setContentCompressionResistancePriority(.init(480), for: .horizontal)
        }

        let footerStack = HubTheme.makeStack([
            footerUpdateBox,
            displayErrorLabel,
            HubTheme.makeSpacer(),
            remoteUnlockCheckbox,
            launchAtLoginCheckbox
        ], orientation: .horizontal, alignment: .centerY, spacing: 12)
        footerBar.addSubview(footerStack)
        footerStack.pinEdges(to: footerBar, horizontal: 18, vertical: 12)

        NSLayoutConstraint.activate([
            scrollView.topAnchor.constraint(equalTo: titlebarContainer.bottomAnchor),
            scrollView.leadingAnchor.constraint(equalTo: rootView.leadingAnchor),
            scrollView.trailingAnchor.constraint(equalTo: rootView.trailingAnchor),
            scrollView.bottomAnchor.constraint(equalTo: footerDivider.topAnchor),

            footerDivider.leadingAnchor.constraint(equalTo: rootView.leadingAnchor),
            footerDivider.trailingAnchor.constraint(equalTo: rootView.trailingAnchor),
            footerDivider.bottomAnchor.constraint(equalTo: footerBar.topAnchor),

            footerBar.leadingAnchor.constraint(equalTo: rootView.leadingAnchor),
            footerBar.trailingAnchor.constraint(equalTo: rootView.trailingAnchor),
            footerBar.bottomAnchor.constraint(equalTo: rootView.bottomAnchor)
        ])
    }

    private func refreshPublicPeers() {
        guard let state = renderedState, state.shareTab == .publicServer else { return }
        let pub = state.publicServer
        peerRequest?.cancel()
        devicesSpinner.isHidden = false
        devicesSpinner.startAnimation(nil)
        if peerRowsByID.isEmpty {
            emptyCard.isHidden = true
            peersCard.isHidden = true
        }
        peerRequest = Task { [weak self, fetchPublicPeers] in
            let result = try? await fetchPublicPeers(pub.config)
            guard !Task.isCancelled, let self else { return }
            let store = PublicDeviceStore(pub.config.serverURL)
            let ids = store.recent
            var peers = result ?? []
            peers.removeAll { $0.id == pub.deviceID }
            peers.sort { (ids.firstIndex(of: $0.id) ?? Int.max) < (ids.firstIndex(of: $1.id) ?? Int.max) }
            devicesSpinner.stopAnimation(nil)
            devicesSpinner.isHidden = true
            clearPeerRowsIfNeeded()
            emptyCard.isHidden = result != nil && !peers.isEmpty
            peersCard.isHidden = peers.isEmpty
            if !emptyCard.isHidden {
                emptyIconView.image = HubTheme.symbolImage(result == nil ? "wifi.exclamationmark" : "laptopcomputer.and.iphone", size: 22, weight: .regular)
                emptyTitleLabel.stringValue = AppLanguage.t(result == nil ? "public.unavailable" : "public.empty")
                emptySubtitleLabel.stringValue = AppLanguage.t("public.inactive")
                emptyAICopyButton.isHidden = true
            }
            let select: (DesktopPeer) -> Void = { [weak self] target in
                guard let self else { return }
                remoteID.stringValue = target.id
                accessPassword.stringValue = ""
                viewerError.isHidden = true
                viewerCard.scrollToVisible(viewerCard.bounds)
                view.window?.makeFirstResponder(accessPassword)
            }
            for peer in peers {
                let name = peer.name.flatMap { $0.isEmpty ? nil : $0 } ?? peer.id
                let device = DesktopPeer(id: peer.id, name: name, available: peer.online, deviceType: "desktop")
                let detail = [name == peer.id ? nil : peer.id, ids.contains(peer.id) ? AppLanguage.t("public.recent") : nil]
                    .compactMap { $0 }.joined(separator: " · ")
                let row = PeerRow(peer: device, incoming: false, isConnecting: false, publicDetail: detail,
                                  onRemove: { [weak self] in self?.confirmRemoval(device, store: store) },
                                  onConnect: { [weak self] target in
                                      guard let self, connectButton.isEnabled else { return }
                                      select(target)
                                      startRemoteConnection(savedFor: store)
                                  }, onWake: { _ in }, onCopyURL: select, onOpenTroubleshooting: {})
                peerRowsByID[peer.id] = row
                appendPeerRow(row)
            }
            notifyDesiredHeight()
        }
    }

    private func confirmRemoval(_ device: DesktopPeer, store: PublicDeviceStore) {
        guard let window = view.window, connectButton.isEnabled else { return }
        let alert = NSAlert()
        alert.messageText = AppLanguage.shared.t("public.removeTitle", ["name": device.name])
        alert.informativeText = AppLanguage.t("public.removeHint")
        alert.addButton(withTitle: AppLanguage.t("public.cancel"))
        alert.addButton(withTitle: AppLanguage.t("public.remove")).hasDestructiveAction = true
        alert.beginSheetModal(for: window) { [weak self] response in
            guard response == .alertSecondButtonReturn, let self else { return }
            guard store.remove(device.id) else {
                viewerError.stringValue = AppLanguage.t("public.keychain")
                viewerError.isHidden = false
                viewerCard.scrollToVisible(viewerCard.bounds)
                return
            }
            if normalizedID == device.id {
                remoteID.stringValue = ""
                accessPassword.stringValue = ""
                viewerError.isHidden = true
            }
            refreshPublicPeers()
        }
    }

    private var normalizedID: String {
        remoteID.stringValue.filter { !$0.isWhitespace && $0 != "-" }
    }

    private func login(_ url: URL, id: String, password: String, server: String, saved: Bool) {
        connectButton.isEnabled = false
        Task { [weak self] in
            guard let self else { return }
            defer {
                connectButton.isEnabled = true
                viewerError.isHidden = viewerError.stringValue.isEmpty
                notifyDesiredHeight()
            }
            do {
                let link = try await authenticate(url, id, password)
                guard PublicDeviceStore(publicCard.serverURLField.stringValue).server == PublicDeviceStore(server).server,
                      normalizedID == id else { return }
                guard openLogin(link) else { viewerError.stringValue = AppLanguage.t("public.openFailed"); return }
                accessPassword.stringValue = ""
                if !PublicDeviceStore(server).connected(id, newPassword: saved ? nil : password) {
                    viewerError.stringValue = AppLanguage.t("public.saveFailed")
                }
                refreshPublicPeers()
            } catch {
                if saved {
                    viewerCard.scrollToVisible(viewerCard.bounds)
                    view.window?.makeFirstResponder(accessPassword)
                }
                viewerError.stringValue = AppLanguage.t((error as? URLError)?.code == .userAuthenticationRequired ? "public.denied" : "public.failed")
            }
        }
    }

    @objc private func connectRemote() {
        startRemoteConnection(savedFor: nil)
    }

    static func parsePublicDeviceInfo(_ text: String) -> (id: String, password: String, serverURL: String?)? {
        var foundID: String?
        var foundPassword = ""
        var foundURL: String?
        let lines = text.components(separatedBy: .newlines)
        for raw in lines {
            let line = raw.trimmingCharacters(in: .whitespacesAndNewlines)
            if line.isEmpty { continue }
            let lower = line.lowercased()
            if let colon = line.firstIndex(of: ":") ?? line.firstIndex(of: "：") {
                let key = line[..<colon].trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
                let val = line[line.index(after: colon)...].trimmingCharacters(in: .whitespacesAndNewlines)
                if key == "id" || key == "device id" || key == "设备 id" || key == "设备id" {
                    let digits = val.filter(\.isNumber)
                    if (6...12).contains(digits.count) { foundID = digits }
                    continue
                }
                if key == "password" || key == "pwd" || key == "pass" || key == "密码" || key == "访问密码" || key == "当前密码" {
                    if val != "-" { foundPassword = val }
                    continue
                }
                if key == "server" || key == "server url" || key == "服务器" || key == "服务器地址" {
                    if val.lowercased().hasPrefix("http://") || val.lowercased().hasPrefix("https://") {
                        foundURL = val
                    }
                    continue
                }
            }
            if lower.hasPrefix("http://") || lower.hasPrefix("https://") {
                if foundURL == nil { foundURL = line }
                continue
            }
            if foundID == nil {
                let digits = line.filter(\.isNumber)
                if (6...12).contains(digits.count) && line.allSatisfy({ $0.isNumber || $0.isWhitespace || $0 == "-" }) {
                    foundID = digits
                }
            }
        }
        guard let id = foundID else { return nil }
        return (id, foundPassword, foundURL)
    }

    private func pasteRemoteInfo() {
        let text = readClipboard() ?? ""
        guard let parsed = Self.parsePublicDeviceInfo(text) else {
            viewerError.stringValue = AppLanguage.t("public.pasteEmpty")
            viewerError.isHidden = false
            notifyDesiredHeight()
            return
        }
        remoteID.stringValue = parsed.id
        accessPassword.stringValue = parsed.password
        if publicCard.serverURLField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
           let url = parsed.serverURL, !url.isEmpty {
            publicCard.serverURLField.stringValue = url
        }
        viewerError.stringValue = ""
        viewerError.isHidden = true
        notifyDesiredHeight()
    }

    private func resolvedHostPasswordDraft(for pub: PublicServerState) -> String {
        let entered = hostPasswordField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
        if entered.isEmpty { return "" }
        if pub.config.password.isEmpty && entered == pub.effectivePassword { return "" }
        return entered
    }

    private func commitHostPassword() {
        guard let pub = renderedState?.publicServer else { return }
        let nextPassword = resolvedHostPasswordDraft(for: pub)
        if nextPassword == pub.config.password {
            if hostPasswordField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
               !pub.effectivePassword.isEmpty {
                hostPasswordField.stringValue = pub.effectivePassword
                lastSyncedHostPassword = pub.effectivePassword
            }
            return
        }
        var cfg = pub.config
        cfg.password = nextPassword
        lastSyncedHostPassword = nil
        model.savePublicServer(cfg)
    }

    @objc private func commitHostPasswordAction(_ sender: Any?) {
        commitHostPassword()
        hostPasswordFocused = false
        if let window = view.window, window.firstResponder === hostPasswordField.currentEditor() {
            window.makeFirstResponder(nil)
        }
        updateHostActionButton()
    }

    private var isEditingHostPassword: Bool {
        hostPasswordFocused || (hostPasswordField.currentEditor().map { view.window?.firstResponder === $0 } ?? false)
    }

    private func updateHostActionButton() {
        let lang = AppLanguage.shared
        let copied = renderedState?.publicServer.copied ?? false
        let title = isEditingHostPassword
            ? lang.t("public.save")
            : lang.t(copied ? "public.copied" : "public.copyInfo")
        hostCopyButton.configure(title: title)
    }

    private func startRemoteConnection(savedFor store: PublicDeviceStore?) {
        guard connectButton.isEnabled else { return }
        let id = normalizedID
        let server = store?.server ?? publicCard.serverURLField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
        if let store, store.server != PublicDeviceStore(publicCard.serverURLField.stringValue).server {
            viewerError.stringValue = AppLanguage.t("public.unsaved")
        } else if !(6...12).contains(id.utf8.count) || !id.utf8.allSatisfy({ (48...57).contains($0) }) {
            viewerError.stringValue = AppLanguage.t("public.invalidID")
        } else if var parts = URLComponents(string: server),
                  ["http", "https"].contains(parts.scheme?.lowercased() ?? ""),
                  parts.host?.isEmpty == false, parts.user == nil, parts.password == nil,
                  parts.port.map({ (1...65535).contains($0) }) ?? true {
            parts.path = "/_login"
            parts.query = store == nil && accessPassword.stringValue.isEmpty ? "id=" + id : nil
            parts.fragment = nil
            if let store, let url = parts.url {
                do {
                    if let password = try store.password(for: id) {
                        viewerError.stringValue = ""
                        login(url, id: id, password: password, server: server, saved: true)
                    } else {
                        viewerError.stringValue = AppLanguage.t("public.enter")
                    }
                } catch {
                    viewerError.stringValue = AppLanguage.t("public.keychain")
                }
            } else if !accessPassword.stringValue.isEmpty, let url = parts.url {
                viewerError.stringValue = ""
                login(url, id: id, password: accessPassword.stringValue, server: server, saved: false)
            } else {
                viewerError.stringValue = parts.url.map(openLogin) == true ? "" : AppLanguage.t("public.openFailed")
            }
        } else {
            viewerError.stringValue = AppLanguage.t("public.invalidURL")
        }
        viewerError.isHidden = viewerError.stringValue.isEmpty
        notifyDesiredHeight()
    }

    private func bindCallbacks() {
        tailscaleCard.onCopyLink = { [weak self] in self?.model.copyURL() }
        tailscaleCard.onCopyErrorForAI = { [weak self] in self?.model.copyTroubleshootingForAI(.tailscale) }

        directCard.onToggleEnabled = { [weak self] in self?.model.setDirectEnabled($0) }
        directCard.onSelectAddress = { [weak self] in self?.model.selectedDirectAddress = $0 }
        directCard.onCopyLink = { [weak self] in self?.model.copyDirectURL() }
        directCard.onRotateToken = { [weak self] in self?.model.rotateDirectToken() }
        directCard.onCopyErrorForAI = { [weak self] in self?.model.copyTroubleshootingForAI(.direct) }
        directCard.onSetPort = { [weak self] port, done in
            guard let self else { done(nil); return }
            self.model.setDirectPort(port, completion: done)
        }
        publicCard.copyButton.onClick = { [weak self] in
            guard let self else { return }
            guard let text = publicCard.clipboardText else { NSSound.beep(); return }
            NSPasteboard.general.clearContents()
            if NSPasteboard.general.setString(text, forType: .string) {
                publicCard.copyButton.configure(title: AppLanguage.t("public.copied"))
                DispatchQueue.main.asyncAfter(deadline: .now() + 1.6) { [weak self] in
                    self?.publicCard.copyButton.configure(title: AppLanguage.t("public.copyInfo"))
                }
            }
        }
        publicCard.pasteButton.onClick = { [weak self] in
            guard let self else { return }
            guard publicCard.pasteServer(readClipboard() ?? "") else { NSSound.beep(); return }
            view.window?.makeFirstResponder(publicCard.saveButton)
        }
        publicCard.onSave = { [weak self] cfg in
            guard let self else { return }
            var updated = cfg
            if let pub = self.renderedState?.publicServer {
                updated.password = self.resolvedHostPasswordDraft(for: pub)
            }
            self.lastSyncedHostPassword = nil
            self.model.savePublicServer(updated)
        }

        model.onChange = { [weak self] state in self?.render(state) }

        let langObs = NotificationCenter.default.addObserver(forName: AppLanguage.didChangeNotification, object: nil, queue: .main) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self else { return }
                self.render(self.model.makeState())
            }
        }
        let updObs = NotificationCenter.default.addObserver(forName: AppUpdater.didChangeNotification, object: model.updater, queue: .main) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self else { return }
                self.render(self.model.makeState())
            }
        }
        observers = [langObs, updObs]
    }

    func render(_ state: HubState, force: Bool = false) {
        guard force || state != renderedState else { return }
        let tabChanged = renderedState?.shareTab != state.shareTab
        let reloadPeers = renderedState?.shareTab != state.shareTab || renderedState?.publicServer.config != state.publicServer.config ||
            renderedState?.publicServer.deviceID != state.publicServer.deviceID || renderedState?.languageCode != state.languageCode
        if reloadPeers && (state.shareTab == .publicServer || renderedState?.shareTab == .publicServer) {
            clearPeerRowsIfNeeded()
        }
        renderedState = state

        let lang = AppLanguage.shared
        let permissionsReady = state.screenRecording && state.accessibility

        // Titlebar tabs & right controls
        let tsActive = state.remoteURL != nil && state.networkError == nil
        let dnActive = state.directEnabled && state.directError == nil
        let pubActive = state.publicServer.status == .online
        tailscaleTabBtn.update(selected: state.shareTab == .tailscale, active: tsActive)
        directTabBtn.update(selected: state.shareTab == .direct, active: dnActive)
        publicTabBtn.setTitle(lang.t("public.tab"))
        publicTabBtn.update(selected: state.shareTab == .publicServer, active: pubActive)
        titlebarTabsContainer.isHidden = false

        hostSection.isHidden = state.shareTab != .publicServer
        viewerSection.isHidden = state.shareTab != .publicServer
        refreshPublic.isHidden = state.shareTab != .publicServer
        if tabChanged && state.shareTab == .publicServer,
           isEditingHostPassword {
            hostPasswordFocused = false
            view.window?.makeFirstResponder(nil)
        }
        hostTitle.stringValue = lang.t("public.thisDevice")
        viewerTitle.stringValue = lang.t("public.viewer")
        let pub = state.publicServer
        hostIDField.stringValue = pub.deviceID.isEmpty ? "—" : pub.deviceID
        hostIDField.textColor = pub.deviceID.isEmpty ? .secondaryLabelColor : .labelColor
        hostPasswordField.placeholderString = lang.t("public.autoGenerated")
        hostPasswordField.setAccessibilityLabel(lang.t("public.effectivePassword"))
        if !isEditingHostPassword && lastSyncedHostPassword != pub.effectivePassword {
            lastSyncedHostPassword = pub.effectivePassword
            hostPasswordField.stringValue = pub.effectivePassword
        }
        let actionTitles = [lang.t("devices.connect"), lang.t("public.copyInfo"), lang.t("public.copied"), lang.t("public.save"), lang.t("public.paste")]
        hostCopyButton.setStableWidth(forTitles: actionTitles)
        connectButton.setStableWidth(forTitles: actionTitles)
        updateHostActionButton()
        connectButton.configure(title: lang.t("devices.connect"))
        pasteButton.configure(title: lang.t("public.paste"))
        pasteHintLabel.stringValue = lang.t("public.pasteHint")
        accessPassword.toolTip = lang.t("public.enter")
        accessPassword.placeholderString = lang.t("public.access")
        accessPassword.setAccessibilityLabel(lang.t("public.access"))
        refreshPublic.configure(title: lang.t("public.refresh"))
        if reloadPeers {
            peerRequest?.cancel()
            refreshPublicPeers()
        }
        remoteID.placeholderString = lang.t("public.target")
        remoteID.setAccessibilityLabel(lang.t("public.target"))

        let online = tsActive || dnActive || pubActive
        let ready = online && permissionsReady
        statusLabel.stringValue = !online
            ? lang.t("status.offline")
            : (!permissionsReady
                ? lang.t("status.setupNeeded")
                : (state.connections > 0
                    ? lang.t("status.connected", ["count": "\(state.connections)"])
                    : lang.t("status.ready")))
        let statusColor: NSColor = ready ? .systemGreen : .systemOrange
        statusLabel.textColor = ready ? .labelColor : .systemOrange
        statusDot.style = .fill(statusColor)
        statusPill.style = .fill(statusColor, alpha: 0.11)

        // Share section
        shareTitleLabel.stringValue = lang.t("share.title")
        permissionsBanner.view.isHidden = permissionsReady
        if !permissionsReady {
            permissionsBanner.update(state: state, lang: lang)
        }
        let showShareCard = permissionsReady || state.shareTab == .publicServer
        shareCard.isHidden = !showShareCard
        if !showShareCard {
            directCard.closePortPopover()
        } else {
            tailscaleCard.view.isHidden = state.shareTab != .tailscale
            directCard.view.isHidden = state.shareTab != .direct
            publicCard.view.isHidden = state.shareTab != .publicServer
            switch state.shareTab {
            case .tailscale:
                directCard.closePortPopover()
                tailscaleCard.update(state: state, lang: lang)
            case .direct:
                directCard.update(state: state, lang: lang)
            case .publicServer:
                directCard.closePortPopover()
                publicCard.update(state: state, lang: lang)
            }
        }

        // Devices section
        devicesTitleLabel.stringValue = lang.t("devices.title")
        if state.shareTab != .publicServer {
            renderLocalDevices(state, lang: lang)
        }

        // Footer
        updateFooterUpdaterControl(state: state, lang: lang)
        displayErrorLabel.stringValue = state.displayError ?? ""
        displayErrorLabel.isHidden = (state.displayError == nil)

        let checkboxAttrs: [NSAttributedString.Key: Any] = [
            .font: NSFont.systemFont(ofSize: 12.5),
            .foregroundColor: NSColor.secondaryLabelColor
        ]
        remoteUnlockCheckbox.attributedTitle = NSAttributedString(string: lang.t("footer.remoteUnlock"), attributes: checkboxAttrs)
        remoteUnlockCheckbox.state = state.lockScreenAccess ? .on : .off
        remoteUnlockCheckbox.toolTip = lang.t("footer.remoteUnlockHelp")

        launchAtLoginCheckbox.attributedTitle = NSAttributedString(string: lang.t("footer.launchAtLogin"), attributes: checkboxAttrs)
        launchAtLoginCheckbox.state = state.launchAtLogin ? .on : .off

        notifyDesiredHeight()
    }

    private func makeFooterHoverControl(hoverTint: NSColor, hoverAlpha: CGFloat) -> HubActionControl {
        let btn = HubActionControl()
        btn.wantsLayer = true
        btn.translatesAutoresizingMaskIntoConstraints = false
        btn.tracksHover = true
        btn.focusRingCornerRadius = 6
        btn.layer?.cornerRadius = 6
        btn.layer?.cornerCurve = .continuous
        btn.hoverFill = (hoverTint, 0, hoverAlpha)
        return btn
    }

    private func makeFooterIconButton(symbol: String, size: CGFloat, tint: NSColor, tooltip: String, a11y: String, onClick: @escaping () -> Void) -> NSView {
        let btn = makeFooterHoverControl(hoverTint: tint, hoverAlpha: 0.12)
        let icon = HubTheme.makeSymbolView(symbol, size: size, weight: .semibold, tint: tint)
        btn.addSubview(icon)
        btn.pinSize(width: 24, height: 22)
        icon.pinCenter(in: btn)
        btn.toolTip = tooltip
        btn.customAccessibilityLabel = a11y
        btn.onClick = onClick
        return btn
    }

    private func makeFooterSpinnerBox(tooltip: String) -> NSView {
        let box = NSView()
        box.translatesAutoresizingMaskIntoConstraints = false
        let sp = NSProgressIndicator()
        sp.style = .spinning
        sp.controlSize = .small
        sp.translatesAutoresizingMaskIntoConstraints = false
        sp.startAnimation(nil)
        box.addSubview(sp)
        box.toolTip = tooltip
        box.pinSize(width: 22, height: 22)
        sp.pinCenter(in: box)
        return box
    }

    private func updateFooterUpdaterControl(state: HubState, lang: AppLanguage) {
        if lastFooterUpdaterState == state.updaterState,
           lastFooterLanguageCode == state.languageCode,
           lastFooterAppVersion == state.appVersion,
           currentFooterUpdateView != nil {
            return
        }

        if case .downloading(let version, let progress) = state.updaterState,
           case .downloading = lastFooterUpdaterState,
           let ring = currentFooterUpdateView as? CustomDrawView {
            ring.content = .progressRing(progress)
            ring.toolTip = lang.t("update.downloading", ["version": version, "pct": "\(Int(progress * 100))"])
            lastFooterUpdaterState = state.updaterState
            lastFooterLanguageCode = state.languageCode
            lastFooterAppVersion = state.appVersion
            return
        }

        currentFooterUpdateView?.removeFromSuperview()
        let next: NSView

        let updater = model.updater
        switch state.updaterState {
        case .available(let release):
            let text = lang.t("menu.updateAvailable", ["version": release.version])
            next = makeFooterIconButton(symbol: "arrow.up.circle.fill", size: 16, tint: .controlAccentColor, tooltip: text, a11y: text) {
                updater.presentAvailableUpdate(release)
            }
        case .downloading(let version, let progress):
            let ring = CustomDrawView(width: 23, height: 15, content: .progressRing(progress))
            ring.toolTip = lang.t("update.downloading", ["version": version, "pct": "\(Int(progress * 100))"])
            next = ring
        case .verifying:
            next = makeFooterSpinnerBox(tooltip: lang.t("update.verifying"))
        case .installing:
            next = makeFooterSpinnerBox(tooltip: lang.t("update.installing"))
        case .error(let message):
            let a11y = message.isEmpty ? lang.t("menu.checkUpdates") : message
            next = makeFooterIconButton(symbol: "exclamationmark.circle.fill", size: 15, tint: .systemOrange, tooltip: message, a11y: a11y) {
                updater.retryInstall()
            }
        case .idle, .checking:
            let btn = makeFooterHoverControl(hoverTint: .labelColor, hoverAlpha: 0.06)
            let versionLabel = HubTheme.makeLabel("v\(state.appVersion)", size: 12, weight: .medium, monospaced: true, color: .secondaryLabelColor)
            versionLabel.setContentCompressionResistancePriority(.required, for: .horizontal)
            let stack = HubTheme.makeStack([versionLabel], orientation: .horizontal, alignment: .centerY, spacing: 5)
            if case .checking = state.updaterState {
                let sp = NSProgressIndicator()
                sp.style = .spinning
                sp.controlSize = .mini
                sp.startAnimation(nil)
                stack.addArrangedSubview(sp)
            }
            btn.addSubview(stack)
            stack.pinEdges(to: btn, horizontal: 6, vertical: 2)
            btn.hoverLabel = versionLabel
            btn.toolTip = lang.t("menu.checkUpdates")
            btn.customAccessibilityLabel = "v\(state.appVersion), \(lang.t("menu.checkUpdates"))"
            btn.onClick = { updater.checkForUpdates(manual: true) }
            next = btn
        }

        footerUpdateBox.addSubview(next)
        NSLayoutConstraint.activate([
            next.leadingAnchor.constraint(equalTo: footerUpdateBox.leadingAnchor),
            next.trailingAnchor.constraint(equalTo: footerUpdateBox.trailingAnchor),
            next.centerYAnchor.constraint(equalTo: footerUpdateBox.centerYAnchor)
        ])
        currentFooterUpdateView = next
        lastFooterUpdaterState = state.updaterState
        lastFooterLanguageCode = state.languageCode
        lastFooterAppVersion = state.appVersion
    }

    private func renderLocalDevices(_ state: HubState, lang: AppLanguage) {
        let showSpinner = state.discovering && state.peers.isEmpty
        devicesSpinner.isHidden = !showSpinner
        if showSpinner { devicesSpinner.startAnimation(nil) } else { devicesSpinner.stopAnimation(nil) }

        if let error = state.discoveryError, state.peers.isEmpty {
            emptyCard.isHidden = false
            peersCard.isHidden = true
            clearPeerRowsIfNeeded()
            let showAI = !AITroubleshoot.isSimpleTailscalePrerequisite(error)
            let tunRequired = error == TSAccess.AccessError.tunRequired.errorDescription
            emptyIconView.image = HubTheme.symbolImage("wifi.exclamationmark", size: 22, weight: .regular)
            emptyTitleLabel.stringValue = lang.t("devices.errorTitle")
            if error == TSAccess.AccessError.notInstalled.errorDescription {
                emptySubtitleLabel.stringValue = lang.t("tailscale.notInstalled")
            } else {
                emptySubtitleLabel.stringValue = tunRequired ? lang.t("tailscale.tunRequired") : (showAI ? lang.t("ai.tailscaleFailed") : error)
            }
            emptyAICopyButton.isHidden = !showAI
            if showAI {
                configureAICopyButton(emptyAICopyButton, copied: state.aiCopiedTarget == .discovery, lang: lang)
            }
        } else if state.peers.isEmpty {
            emptyCard.isHidden = false
            peersCard.isHidden = true
            clearPeerRowsIfNeeded()
            emptyIconView.image = HubTheme.symbolImage("laptopcomputer.and.iphone", size: 22, weight: .regular)
            emptyTitleLabel.stringValue = state.discovering ? lang.t("devices.looking") : lang.t("devices.emptyTitle")
            emptySubtitleLabel.stringValue = lang.t("devices.emptySub")
            emptyAICopyButton.isHidden = true
        } else {
            emptyCard.isHidden = true
            peersCard.isHidden = false
            syncPeerRows(state: state, lang: lang)
        }
    }

    private func appendPeerRow(_ row: PeerRow) {
        if !peersStack.arrangedSubviews.isEmpty {
            peersStack.addArrangedSubview(HubTheme.makeDivider(alpha: 0.45, leadingInset: 62))
        }
        peersStack.addArrangedSubview(row.view)
    }

    private func removeAllPeerStackSubviews() {
        for view in peersStack.arrangedSubviews {
            peersStack.removeArrangedSubview(view)
            view.removeFromSuperview()
        }
    }

    private func clearPeerRowsIfNeeded() {
        guard !peerRowsByID.isEmpty else { return }
        removeAllPeerStackSubviews()
        peerRowsByID.removeAll()
        renderedPeerIDs.removeAll()
    }

    private func syncPeerRows(state: HubState, lang: AppLanguage) {
        let newIDs = state.peers.map(\.id)

        if newIDs != renderedPeerIDs {
            for id in Array(peerRowsByID.keys) where !newIDs.contains(id) {
                peerRowsByID.removeValue(forKey: id)
            }
            removeAllPeerStackSubviews()

            for peer in state.peers {
                let row: PeerRow
                if let existing = peerRowsByID[peer.id] {
                    row = existing
                } else {
                    let created = PeerRow(
                        peer: peer,
                        incoming: state.incomingPeerIDs.contains(peer.id),
                        isConnecting: state.connectingPeerIDs.contains(peer.id),
                        isWaking: state.wakingPeerIDs.contains(peer.id),
                        wakeFeedback: state.peerWakeFeedback[peer.id],
                        copiedURL: state.copiedPeerID == peer.id,
                        onConnect: { [weak self] targetPeer in self?.model.connect(to: targetPeer) },
                        onWake: { [weak self] targetPeer in self?.model.wake(peer: targetPeer) },
                        onCopyURL: { [weak self] targetPeer in self?.model.copyPeerURL(targetPeer) },
                        onOpenTroubleshooting: { [weak self] in
                            guard let self else { return }
                            NSWorkspace.shared.open(self.troubleshootingURL())
                        }
                    )
                    peerRowsByID[peer.id] = created
                    row = created
                }
                appendPeerRow(row)
            }
            renderedPeerIDs = newIDs
        }

        for peer in state.peers {
            peerRowsByID[peer.id]?.update(
                peer: peer,
                incoming: state.incomingPeerIDs.contains(peer.id),
                isConnecting: state.connectingPeerIDs.contains(peer.id),
                isWaking: state.wakingPeerIDs.contains(peer.id),
                wakeFeedback: state.peerWakeFeedback[peer.id],
                copiedURL: state.copiedPeerID == peer.id,
                lang: lang
            )
        }
    }

    func naturalContentHeight() -> CGFloat {
        rootView.layoutSubtreeIfNeeded()
        documentView.layoutSubtreeIfNeeded()
        let scrollContentHeight = documentView.fittingSize.height
        let footerHeight = max(44, footerBar.fittingSize.height + 1)
        return scrollContentHeight + HubTheme.titlebarHeight + footerHeight
    }

    private func notifyDesiredHeight() {
        let desired = naturalContentHeight()
        if desired > 0 {
            onDesiredHeight?(desired)
        }
    }

    private func troubleshootingURL() -> URL {
        let map = [
            "zh-Hans": "/zh", "zh-Hant": "/zh-tw", "ja": "/ja", "ko": "/ko",
            "de": "/de", "fr": "/fr", "es": "/es", "pt": "/pt"
        ]
        let prefix = map[AppLanguage.shared.resolvedCode] ?? ""
        return URL(string: "https://tailremote.com\(prefix)/docs#troubleshooting")!
    }

    @objc private func toggleRemoteUnlock(_ sender: NSButton) {
        let desired = sender.state == .on
        render(model.makeState(), force: true)
        model.setLockScreenAccess(desired)
    }

    @objc private func toggleLaunchAtLogin(_ sender: NSButton) {
        let desired = sender.state == .on
        render(model.makeState(), force: true)
        model.setLaunchAtLogin(desired)
    }
}

extension HubViewController: NSTextFieldDelegate {
    func controlTextDidEndEditing(_ obj: Notification) {
        if (obj.object as? NSTextField) === hostPasswordField {
            commitHostPassword()
        }
    }
}

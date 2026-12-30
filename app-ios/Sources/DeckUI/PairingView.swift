import DeckKit
import SwiftUI
#if os(iOS)
import AVFoundation
import UIKit
#endif

/// The way to a computer: three steps and the camera.
struct PairingView: View {
    let deck: Deck
    let strings: Texts
    /// Set when there is a computer already and this is a sheet.
    var close: (() -> Void)?
    @State private var scans = false
    @State private var isWrong = false
    @State private var noCamera = false

    var body: some View {
        ZStack {
            Color(white: 0.5).opacity(0.0001).ignoresSafeArea()
            VStack(spacing: 28) {
                Image(systemName: scans ? "qrcode.viewfinder" : "desktopcomputer.and.arrow.down").font(.system(size: 54, weight: .medium))
                    .foregroundStyle(.tint).accessibilityHidden(true)
                Text(strings["ios.pair.title"]).font(.largeTitle.bold()).multilineTextAlignment(.center)
                if scans {
                    camera
                } else {
                    VStack(alignment: .leading, spacing: 16) {
                        ForEach(1..<4, id: \.self) { step in
                            HStack(alignment: .firstTextBaseline, spacing: 14) {
                                Text(verbatim: "\(step)").font(.headline).foregroundStyle(.tint).frame(width: 18)
                                Text(strings["ios.pair.step_\(step)"]).frame(maxWidth: .infinity, alignment: .leading)
                            }
                        }
                    }
                    .font(.title3)
                    Button { start() } label: { Text(strings["ios.pair.scan"]).font(.headline).frame(maxWidth: .infinity, minHeight: 34) }
                        .buttonStyle(.borderedProminent).buttonBorderShape(.capsule).controlSize(.large)
                }
                if noCamera {
                    Text(strings["ios.pair.no_camera"]).multilineTextAlignment(.center).foregroundStyle(.secondary)
                    #if os(iOS)
                    Button(strings["ios.pair.open_settings"]) {
                        if let url = URL(string: UIApplication.openSettingsURLString) { UIApplication.shared.open(url) }
                    }
                    #endif
                }
                if isWrong { Text(strings["ios.pair.wrong_code"]).foregroundStyle(.red) }
                if let close { Button(strings["common.cancel"], action: close) }
            }
            .padding(28).frame(maxWidth: 480)
        }
    }

    private func start() {
        #if os(iOS)
        Task {
            let allowed = await AVCaptureDevice.requestAccess(for: .video)
            (scans, noCamera) = (allowed, !allowed)
        }
        #endif
    }

    @ViewBuilder
    private var camera: some View {
        #if os(iOS)
        CodeCamera { code in
            isWrong = !deck.pair(code: code)
            if !isWrong { close?() }
            return !isWrong
        }
        .aspectRatio(1, contentMode: .fit).frame(maxWidth: 340).clipShape(RoundedRectangle(cornerRadius: 32, style: .continuous))
        #endif
    }
}

#if os(iOS)
/// The camera, looking for QR codes until `found` accepts one.
private struct CodeCamera: UIViewRepresentable {
    let found: (String) -> Bool

    func makeUIView(context: Context) -> Preview { Preview(found: found) }
    func updateUIView(_ view: Preview, context: Context) {}
    static func dismantleUIView(_ view: Preview, coordinator: ()) { view.stop() }

    final class Preview: UIView, AVCaptureMetadataOutputObjectsDelegate {
        override class var layerClass: AnyClass { AVCaptureVideoPreviewLayer.self }

        /// Starting and stopping take a while; AVCaptureSession may be used from one queue of one's own.
        private struct Session: @unchecked Sendable { let capture = AVCaptureSession() }
        private let session = Session()
        private let queue = DispatchQueue(label: "org.deckpult.deck.camera")
        private let found: (String) -> Bool
        private var last = ""
        private var rotation: AVCaptureDevice.RotationCoordinator?
        private var rotationChange: NSKeyValueObservation?

        init(found: @escaping (String) -> Bool) {
            self.found = found
            super.init(frame: .zero)
            guard let layer = layer as? AVCaptureVideoPreviewLayer, let camera = AVCaptureDevice.default(for: .video),
                  let input = try? AVCaptureDeviceInput(device: camera), session.capture.canAddInput(input)
            else { return }
            session.capture.addInput(input)
            let output = AVCaptureMetadataOutput()
            session.capture.addOutput(output)
            output.setMetadataObjectsDelegate(self, queue: .main)
            output.metadataObjectTypes = [.qr]
            layer.session = session.capture
            layer.videoGravity = .resizeAspectFill
            let rotation = AVCaptureDevice.RotationCoordinator(device: camera, previewLayer: layer)
            self.rotation = rotation
            rotationChange = rotation.observe(\.videoRotationAngleForHorizonLevelPreview, options: [.initial, .new]) { [weak self] _, _ in
                Task { @MainActor in self?.turn() }
            }
            queue.async { [session] in session.capture.startRunning() }
        }

        @available(*, unavailable) required init?(coder: NSCoder) { fatalError("not used") }

        private func turn() {
            guard let angle = rotation?.videoRotationAngleForHorizonLevelPreview, let connection = (layer as? AVCaptureVideoPreviewLayer)?.connection,
                  connection.isVideoRotationAngleSupported(angle) else { return }
            connection.videoRotationAngle = angle
        }

        func stop() { queue.async { [session] in session.capture.stopRunning() } }

        nonisolated func metadataOutput(_ output: AVCaptureMetadataOutput, didOutput objects: [AVMetadataObject], from connection: AVCaptureConnection) {
            let code = objects.lazy.compactMap { ($0 as? AVMetadataMachineReadableCodeObject)?.stringValue }.first
            MainActor.assumeIsolated {
                guard let code, code != last else { return }
                last = code
                if found(code) { stop() }
            }
        }
    }
}
#endif

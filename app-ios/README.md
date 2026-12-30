# app-ios/
Turns an iPhone or iPad into a DeckPult, as an app (D-092). It speaks the device side of the protocol to DeckPult on the computer,
which runs all actions and presses all keys. iOS 17 or later.

## Use
DeckPult on the Mac: menu bar icon, "Use an iPad or phone as a deck…". Scan the code with the app. Both devices must be in the same
network. Pages are made on the computer. The page's name on top opens the list of pages, and from there the settings.

## Build
`swift test --package-path app-ios` runs the tests on the Mac, without a simulator. For a device: `brew install xcodegen`, then
`scripts/gen-ios-project.sh`, open `DeckPultMobile.xcodeproj`, choose your team and run. The project is made from `project.yml`
and not committed. On the command line `xcodebuild` needs `-skipPackagePluginValidation` (the plugin copies `i18n/` into the app).

`PictureTests` draws the screens at the sizes of real devices; its comment says how. Views that need the system (lists, camera,
scrolling) stay empty there.

## Code
| Where | What |
|---|---|
| `DeckKit/Pairing`, `Channel` | the code, the key in the keychain; WebSocket, encryption, finding the computer again with Bonjour |
| `DeckKit/Deck` | the protocol: pages, icons, live values, questions, what the fingers do |
| `DeckKit/Arrangement` | where tiles go: as in the editor, or laid out anew when the device is turned or smaller |
| `DeckUI/Hands`, `Glide` | all fingers at once, swipes, dials, folders that open out of their tile; springs that can be caught |
| `DeckUI/Metrics`, `Palette` | sizes for iPad and iPhone, colours and symbols |
| `App/` | the entry point and icon |

`DeckPultWire` (handshake, encryption, limits), `DeckPultProtocol` and `DeckPultCore` (texts) come from `app-macos`.

## Not there yet
Weather panel, music keys, wallpapers and page transitions of the layout, more than one computer, App Store release (privacy manifest,
export compliance).

Dependencies: SwiftProtobuf (Apache-2.0 with Runtime Library Exception).

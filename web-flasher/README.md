# Web flasher

A web page that installs DeckPult on a new board from the browser, for people without the app (D-044, D-075). Svelte and
Espressif's [esptool-js](https://github.com/espressif/esptool-js) over Web Serial: Chrome or Edge on a computer, and the page
must come over https (or from localhost). Other browsers get a text that says so.

It takes the same steps as the Mac app: the user chooses the board; the page loads that board's image and checks its SHA-256;
the board is asked for its chip and flash size, which only reads; then everything is erased, the image is written at 0 and the
board's memory is compared with it. A board with another chip or less flash is refused before anything is erased. Unlike the app,
the page cannot know whether a board already is somebody's deck, so its warning always says that this would be erased too.

## Commands

```sh
npm ci && npm run check && npm test && npm run build   # here
scripts/build-web-flasher.sh 1.0.0 /tmp/web-flasher    # from the root: the whole site with the firmware, needs PlatformIO
```

The site is a folder of static files that works in any place on a web server; nothing is published by the script.
To try it: `npx vite preview --outDir /tmp/web-flasher` here, then open the address in Chrome. **Installing erases the board.**

## Tests

`src/fake-board.ts` is the board's side of Espressif's serial protocol with a small memory. The tests run the real esptool-js
against it: a good installation, wrong chip, small flash, busy port, no answer, damaged image, pulled cable, faulty memory.
What they cannot show: how a real board resets into its loader and restarts. That needs a real board.

## Licences

esptool-js (Apache-2.0), esp-flasher-stub (Apache-2.0 or MIT), pako (MIT and Zlib), atob-lite (MIT), Svelte (MIT). The build puts
their texts into `licenses.txt` beside the page.

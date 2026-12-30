import { mount } from "svelte";
import App from "./App.svelte";
import "./app.css";
import { loadCredentials } from "./credentials";
import { DeckSession } from "./session.svelte";

const credentials = loadCredentials(location.hash, localStorage);
const session = credentials && new DeckSession(credentials, `ws://${location.host}/deck`);
session?.start();

export default mount(App, { target: document.getElementById("app")!, props: { session } });

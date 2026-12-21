#!/usr/bin/env node
import { deckMain } from "../src/node/cli.js";

const code = await deckMain(process.argv.slice(2));
process.exit(code);

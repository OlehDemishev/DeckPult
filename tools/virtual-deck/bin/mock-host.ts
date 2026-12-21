#!/usr/bin/env node
import { mockHostMain } from "../src/node/cli.js";

const result = await mockHostMain(process.argv.slice(2));
if (typeof result === "number") process.exit(result);

// Must be the first import of `matter-controller.ts`: it has to run before any other matter.js code is loaded.
//
// matter.js is written for programs of its own. Here it is a guest in the plugin host, so it must not read our
// arguments, environment or a config file, catch signals, decide the exit code, or create `~/.matter` for its keys.
import { config } from "@matter/nodejs/config";

config.loadProcessArgv = false;
config.loadProcessEnv = false;
config.loadConfigFile = false;
config.trapProcessSignals = false;
config.trapUnhandledErrors = false;
config.setProcessExitCodeOnError = false;
config.installFilesystem = false;
config.initializeStorage = false;

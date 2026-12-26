#!/usr/bin/env node
/* Unified discovery and execution runner for Driscord web client unit tests. */
import { spawnSync } from "node:child_process";
import { existsSync, readdirSync, readFileSync, statSync } from "node:fs";
import { dirname, join, relative, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const here = dirname(fileURLToPath(import.meta.url));
const repoRoot = resolve(here, "..");
const webDir = join(repoRoot, "client", "web");
const previewDir = join(repoRoot, "client", "web-preview");

// Tests under client/web/ default to --with-wasm so new WASM suites never break
// --js-only CI, while client/web-preview/ defaults to --js-only. Any test file
// may override its default with a first-line `// @web-test: js-only` or
// `// @web-test: with-wasm` directive.
const defaultWebJsTests = new Set([
    "client/web/settings.test.mjs",
]);
const directivePattern = /^\/\/\s*@web-test:\s*(js-only|with-wasm)\s*$/;

function usage() {
    console.error("Usage: node scripts/run_web_tests.mjs (--js-only | --with-wasm) [--list]");
}

function discoverTests(rootDir, label) {
    if (!existsSync(rootDir) || !statSync(rootDir).isDirectory()) {
        console.error(`Missing required web test directory (${label}): ${rootDir}`);
        process.exit(1);
    }
    const found = [];
    function walk(dir) {
        for (const entry of readdirSync(dir, { withFileTypes: true })) {
            if (entry.name.startsWith(".") || entry.name === "node_modules") continue;
            const fullPath = join(dir, entry.name);
            if (entry.isDirectory()) {
                walk(fullPath);
            } else if (entry.isFile() && entry.name.endsWith(".test.mjs")) {
                found.push(relative(repoRoot, fullPath).replaceAll("\\", "/"));
            }
        }
    }
    walk(rootDir);
    return found.sort();
}

function classifyTest(relativePath, defaultMode) {
    const firstLine = readFileSync(join(repoRoot, relativePath), "utf8").split(/\r?\n/, 1)[0] ?? "";
    const match = directivePattern.exec(firstLine);
    if (match) return match[1];
    if (defaultMode === "with-wasm" && defaultWebJsTests.has(relativePath)) return "js-only";
    return defaultMode;
}

function hasEsmPackageScope(startDir) {
    let dir = resolve(startDir);
    while (true) {
        const pkgPath = join(dir, "package.json");
        if (existsSync(pkgPath) && statSync(pkgPath).isFile()) {
            try {
                const pkg = JSON.parse(readFileSync(pkgPath, "utf8"));
                return pkg.type === "module";
            } catch {
                return false;
            }
        }
        const parent = dirname(dir);
        if (parent === dir) return false;
        dir = parent;
    }
}

let mode = null;
let listOnly = false;
for (const arg of process.argv.slice(2)) {
    if (arg === "--js-only" || arg === "--with-wasm") {
        if (mode && mode !== arg) {
            console.error("Cannot combine --js-only and --with-wasm.");
            usage();
            process.exit(2);
        }
        mode = arg;
    } else if (arg === "--list") {
        listOnly = true;
    } else {
        console.error(`Unknown argument: ${arg}`);
        usage();
        process.exit(2);
    }
}

if (!mode) {
    usage();
    process.exit(2);
}

const previewTests = discoverTests(previewDir, "web-preview");
const webTests = discoverTests(webDir, "web");
if (previewTests.length === 0) {
    console.error("No web test files were discovered under client/web-preview/.");
    process.exit(1);
}
if (webTests.length === 0) {
    console.error("No web test files were discovered under client/web/.");
    process.exit(1);
}

const jsOnlyTests = [];
const wasmOnlyTests = [];
for (const file of webTests) {
    if (classifyTest(file, "with-wasm") === "js-only") jsOnlyTests.push(file);
    else wasmOnlyTests.push(file);
}
for (const file of previewTests) {
    if (classifyTest(file, "js-only") === "with-wasm") wasmOnlyTests.push(file);
    else jsOnlyTests.push(file);
}

const selected = mode === "--js-only"
    ? jsOnlyTests
    : [...wasmOnlyTests, ...jsOnlyTests];

if (selected.length === 0) {
    console.error("No web test files were selected.");
    process.exit(1);
}

if (mode === "--with-wasm") {
    if (wasmOnlyTests.length === 0) {
        console.error("No WASM web test files were discovered.");
        process.exit(1);
    }
    if (!listOnly) {
        const runtimeDir = resolve(repoRoot, process.env.DRISCORD_WEB_RUNTIME ?? ".builds/web/runtime");
        for (const required of ["driscord_web.js", "driscord_web.wasm"]) {
            const assetPath = join(runtimeDir, required);
            if (!existsSync(assetPath) || !statSync(assetPath).isFile() || statSync(assetPath).size === 0) {
                console.error(`Missing or empty required WASM runtime asset: ${assetPath}`);
                console.error("Build the web client or set DRISCORD_WEB_RUNTIME to a staged runtime directory.");
                process.exit(1);
            }
        }
        const nodeMajor = Number.parseInt(process.versions.node.split(".")[0], 10);
        if (nodeMajor < 22 && !hasEsmPackageScope(runtimeDir)) {
            console.error(`Node ${process.versions.node} requires an enclosing package.json with {"type":"module"} for ${runtimeDir}/driscord_web.js.`);
            console.error(`Create one in ${dirname(runtimeDir)}/package.json.`);
            process.exit(1);
        }
    }
}

if (listOnly) {
    for (const file of selected) console.log(file);
    process.exit(0);
}

const result = spawnSync(process.execPath, ["--test", ...selected], {
    cwd: repoRoot,
    stdio: "inherit",
    env: process.env,
});

if (result.error) {
    console.error(result.error.message);
    process.exit(1);
}
process.exit(result.status ?? (result.signal ? 1 : 0));

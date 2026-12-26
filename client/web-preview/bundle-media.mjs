import { createRequire } from "node:module";
import { dirname, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const here = dirname(fileURLToPath(import.meta.url));
const defaultEsbuild = resolve(here, "../../.cache/web-typescript/node_modules/esbuild/lib/main.js");

export function loadEsbuild(path = defaultEsbuild) {
    return createRequire(import.meta.url)(path);
}

export async function bundleIife(esbuild, entryPoint, { minify = true, outfile = "bundle.js" } = {}) {
    const result = await esbuild.build({
        entryPoints: [entryPoint],
        outfile,
        bundle: true,
        write: false,
        platform: "browser",
        format: "iife",
        target: "es2022",
        minify,
        charset: "utf8",
        legalComments: "inline",
    });
    return result.outputFiles[0].text;
}

export function minifyProjectScript(esbuild, source, sourcefile) {
    return esbuild.transformSync(source, {
        sourcefile,
        format: "esm",
        target: "es2022",
        minify: true,
        charset: "utf8",
        legalComments: "inline",
    }).code;
}

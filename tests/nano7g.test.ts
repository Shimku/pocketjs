import { describe, expect, test } from "bun:test";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, rmSync } from "node:fs";
import { join, resolve } from "node:path";
import { POCKET_PROFILES } from "../hosts/index.ts";

const ROOT = resolve(import.meta.dir, "..");
const RUNS = resolve(ROOT, ".pocket-build/validation/nano7g");
mkdirSync(RUNS, { recursive: true });
const files = (path: string): string[] => readdirSync(path, { withFileTypes: true }).flatMap(item => item.isDirectory() ? files(join(path, item.name)) : [join(path, item.name)]);

const CONFIGS = [
  "apps/nano7g-hero/pocket.host.config.ts",
  "apps/nano7g-tilt/pocket.host.config.ts",
  "apps/nano7g-samples/hero/pocket.host.config.ts",
  "apps/nano7g-samples/gba-hero/pocket.host.config.ts",
  "apps/nano7g-samples/ipodnano-hero/pocket.host.config.ts",
  "apps/solid-aot-lab/nano7g.host.config.ts",
  "apps/vue-sfc-lab/nano7g.host.config.ts",
];

describe("iPod nano 7G host", () => {
  test("the contract is a 240 x 432 touch panel with no pointer, audio or network", () => {
    const profile = POCKET_PROFILES["nano7g"];
    expect(profile).toBeDefined();
    const text = JSON.stringify(profile);
    expect(text).toContain("input.touch");
    expect(text).not.toContain("input.pointer");
    expect(text).not.toContain("audio");
    expect(text).not.toContain("net.");
  });

  test.each(CONFIGS)("%s compiles to Rust sources with no package", async config => {
    const directory = mkdtempSync(join(RUNS, "test-"));
    try {
      const out = join(directory, "generated"), dependencyFile = join(directory, "generated.d");
      const child = Bun.spawn([process.execPath, resolve(ROOT, "tools/pocket.ts"), "compile", "--aot", "--target", "nano7g", "--config", resolve(ROOT, config), "--project-root", ROOT, "--plan-dir", join(directory, "plans"), "--out", out, "--depfile", dependencyFile], { cwd: ROOT, env: { ...process.env, PATH: "" }, stdout: "pipe", stderr: "pipe" });
      const [status, stdout, stderr] = await Promise.all([child.exited, new Response(child.stdout).text(), new Response(child.stderr).text()]);
      expect({ status, signal: child.signalCode, stderr }, stdout).toEqual({ status: 0, signal: null, stderr: "" });
      expect(existsSync(join(out, "include.rs"))).toBe(true);
      expect(files(out).some(file => /\.(?:pocket|js)$/.test(file))).toBe(false);
      expect(readFileSync(dependencyFile, "utf8")).toContain(resolve(ROOT, "hosts/nano7g/pocket.host.json"));
    } finally { rmSync(directory, { recursive: true, force: true }); }
  }, 120_000);
});

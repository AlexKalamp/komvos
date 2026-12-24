// Runs the same circuits through the native program and the WebAssembly build.
// Both are compiled from the same source, and must agree.
import { execFileSync } from "node:child_process";
import { existsSync, readdirSync, readFileSync } from "node:fs";
import { beforeAll, describe, expect, test } from "vitest";
import createKomvos, { type MainModule } from "../src/wasm/komvos.mjs";

const root = new URL("../../", import.meta.url);
const native = new URL("build/komvos", root).pathname;

/** Largest difference allowed, relative to the native value. */
const TOLERANCE = 1e-12;

interface NativeResult {
  status: string;
  diagnostics: { code: string; line: number; message: string }[];
  voltages: Record<string, number>;
  currents: Record<string, number>;
  unknowns: number;
}

let komvos: MainModule;
beforeAll(async () => {
  if (!existsSync(native)) throw new Error("Build the native program first: cmake -S solver -B build && cmake --build build");
  const wasmBinary = readFileSync(new URL("../src/wasm/komvos.wasm", import.meta.url));
  komvos = await createKomvos({ wasmBinary });
});

function runNative(netlist: string): NativeResult {
  try {
    return JSON.parse(execFileSync(native, ["--json", "-"], { input: netlist, encoding: "utf8" }));
  } catch (error) {
    // Exit code 1 means the circuit was refused; the result is still printed.
    const failure = error as { status: number; stdout: string };
    if (failure.status !== 1) throw error;
    return JSON.parse(failure.stdout);
  }
}

function expectSame(netlist: string): string {
  const expected = runNative(netlist);
  const actual = komvos.solveDc(netlist);
  expect(actual.status).toBe(expected.status);
  expect(actual.unknowns).toBe(expected.unknowns);
  expect(actual.diagnostics.map(({ code, line, message }) => ({ code, line, message }))).toEqual(expected.diagnostics);
  for (const [names, values, reference] of [
    [actual.nodes, actual.voltages, expected.voltages],
    [actual.parts, actual.currents, expected.currents],
  ] as const) {
    expect([...names].sort()).toEqual(Object.keys(reference).sort());
    names.forEach((name, i) => {
      const want = reference[name]!;
      expect(Math.abs(values[i]! - want), name).toBeLessThanOrEqual(TOLERANCE * Math.abs(want));
    });
  }
  return actual.status;
}

describe.each(["circuits", "errors"])("validation/%s", (folder) => {
  const url = new URL(`validation/${folder}/`, root);
  const files = readdirSync(url).filter((name) => name.endsWith(".cir"));
  test.each(files)("%s", (name) => {
    const status = expectSame(readFileSync(new URL(name, url), "utf8"));
    if (folder === "errors") expect(status).toBe("failed");
    else expect(status).not.toBe("failed");
  });
});

test("a circuit big enough to make WebAssembly memory grow", () => {
  const lines = ["V1 n0 0 10"];
  for (let i = 0; i < 1900; ++i) lines.push(`Ra${i} n${i} n${i + 1} ${1 + (i % 7)}k`, `Rb${i} n${i + 1} 0 ${1 + (i % 5)}meg`);
  expect(expectSame(lines.join("\n"))).toBe("solved");
});

test("text that is not a netlist", () => {
  expect(expectSame("καλημέρα\n\"quoted\" \\ text\n")).toBe("failed");
  expect(expectSame("")).toBe("failed");
});

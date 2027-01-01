import { expect, test } from "vitest";
import { brief, complex, engineering, plain } from "../src/format";

test.each([
  [7.5, "V", "7.5 V"],
  [-0.0025, "A", "-2.5 mA"],
  [0, "A", "0 A"],
  [-0, "A", "0 A"],
  [6.580645161, "V", "6.58065 V"],
  [999.9999999, "V", "1 kV"],
  [0.9999999999, "V", "1 V"],
  [1e-15, "A", "1 fA"],
  [8.5102e-20, "A", "8.5102e-20 A"],
  [4.7e6, "V", "4.7 MV"],
  [1.29e-4, "A", "129 µA"],
  [1e18, "V", "1e+18 V"],
])("%d %s is shown as %s", (value, unit, text) => {
  expect(engineering(value, unit)).toBe(text);
});

test("numbers as they are typed", () => {
  expect([1e6, 4700, -0.0025, 1.5e-6, 0, 20, 1e-18].map(brief)).toEqual(["1meg", "4.7k", "-2.5m", "1.5u", "0", "20", "1e-18"]);
});

test("fewer digits on the drawing", () => {
  expect(engineering(6.580645161, "V", 3)).toBe("6.58 V");
  expect(engineering(-4.77419e-3, "A", 3)).toBe("-4.77 mA");
});

test("angles, decibels and complex numbers", () => {
  expect([plain(-3.0103, "dB"), plain(-45, "°"), plain(-1e-300, "°")]).toEqual(["-3.01 dB", "-45°", "0°"]);
  expect(complex(1e-3, 0, "S")).toBe("1 mS");
  expect(complex(0, 6.2832e-4, "S")).toBe("j628.3 µS");
  expect(complex(0, -628.32, "Ω")).toBe("-j628.3 Ω");
  expect(complex(1e-3, 6.2832e-4, "S")).toBe("(1 + j0.6283) mS");
  expect(complex(-0.02, -5, "S")).toBe("(-0.02 - j5) S");
  expect(complex(1, 0, "")).toBe("1");
  expect(complex(2, 1, "")).toBe("(2 + j1)");
});

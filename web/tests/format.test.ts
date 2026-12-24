import { expect, test } from "vitest";
import { engineering } from "../src/format";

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

test("fewer digits on the drawing", () => {
  expect(engineering(6.580645161, "V", 3)).toBe("6.58 V");
  expect(engineering(-4.77419e-3, "A", 3)).toBe("-4.77 mA");
});

import { expect, test } from "vitest";
import { angleTicks, indexAt, logTicks, thin, ticks, toCsv, valueAt } from "../src/waves";

const f = (...v: number[]) => Float64Array.from(v);

test("values between points lie on a straight line", () => {
  const t = f(0, 1, 3), v = f(0, 10, 30);
  expect([0, 0.5, 1, 2, 3].map((x) => valueAt(t, v, x))).toEqual([0, 5, 10, 20, 30]);
  expect([valueAt(t, v, -1), valueAt(t, v, 9)]).toEqual([0, 30]);
  expect([0, 0.9, 1, 2.9, 3, 4].map((x) => indexAt(t, x))).toEqual([0, 0, 1, 1, 2, 2]);
});

test("thinning keeps a one-point spike, both ends, and the order", () => {
  const n = 100_000;
  const t = Float64Array.from({ length: n }, (_, i) => i), v = new Float64Array(n);
  v[54_321] = 7;
  v[54_322] = -7;
  const points = thin(t, v, 500);
  expect(points.length).toBeLessThanOrEqual(2000);
  expect(points).toContainEqual([54_321, 7]);
  expect(points).toContainEqual([54_322, -7]);
  expect([points[0]![0], points.at(-1)![0]]).toEqual([0, n - 1]);
  expect(points.every(([x], i) => i === 0 || x > points[i - 1]![0])).toBe(true);
});

test("axis marks are round numbers inside the range", () => {
  expect(ticks(0, 5e-3, 5).map((t) => +t.toPrecision(6))).toEqual([0, 1e-3, 2e-3, 3e-3, 4e-3, 5e-3]);
  expect(ticks(-1.1, 1.1, 4)).toEqual([-1, 0, 1]);
  expect(ticks(1, 1, 4)).toEqual([]);
  expect(ticks(NaN, 1, 4)).toEqual([]);
});

test("CSV keeps full precision", () => {
  expect(toCsv({ times: f(0, 0.1), signals: [{ id: "V(n1)", unit: "V", values: f(1 / 3, -2e-20) }] }))
    .toBe("time,V(n1)\n0,0.3333333333333333\n0.1,-2e-20\n");
});

test("marks for frequencies: decades, then 2 and 5, then round numbers", () => {
  const hertz = (low: number, high: number, about: number) =>
    logTicks(Math.log10(low), Math.log10(high), about).labelled.map((p) => +(10 ** p).toPrecision(6));
  expect(hertz(1, 1e6, 8)).toEqual([1, 10, 100, 1e3, 1e4, 1e5, 1e6]);
  expect(hertz(1, 1e6, 3)).toEqual([1, 100, 1e4, 1e6]);
  expect(hertz(10, 1000, 8)).toEqual([10, 20, 50, 100, 200, 500, 1000]);
  expect(hertz(15715, 16115, 4)).toEqual([15800, 15900, 16000, 16100]);
  expect(logTicks(0, 0, 4).labelled).toEqual([]);
  expect(angleTicks(-95, 5, 4)).toEqual([-90, -60, -30, 0]);
});

test("thinning looks past gaps", () => {
  const n = 10_000;
  const t = Float64Array.from({ length: n }, (_, i) => i), v = Float64Array.from({ length: n }, (_, i) => (i % 50 === 0 ? NaN : i % 100));
  const shown = thin(t, v, 100).map(([, y]) => y).filter((y) => !Number.isNaN(y));
  expect([Math.min(...shown), Math.max(...shown)]).toEqual([1, 99]);
});

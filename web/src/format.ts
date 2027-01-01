const PREFIXES = ["f", "p", "n", "µ", "m", "", "k", "M", "G", "T"];

/** Rounded, with an SI prefix: 0.0025 A -> "2.5 mA". */
export function engineering(value: number, unit: string, digitsShown = 6): string {
  if (value === 0) return `0 ${unit}`;
  // Round before choosing the prefix, so 999.9999999 V gives 1 kV.
  const [digits, exponentText] = value.toExponential(digitsShown - 1).split("e") as [string, string];
  const exponent = Number(exponentText);
  const group = Math.floor(exponent / 3);
  const prefix = PREFIXES[group + 5];
  if (prefix === undefined) return `${Number(digits)}e${exponentText} ${unit}`;
  const scaled = Number(`${digits}e${exponent - 3 * group}`);
  return `${scaled} ${prefix}${unit}`;
}

/** Rounded, the way a value is typed: 1000000 -> "1meg". */
export function brief(value: number): string {
  const [number, prefix = ""] = engineering(value, "").trim().split(" ") as [string, string?];
  return number + (prefix === "M" ? "meg" : prefix.replace("µ", "u"));
}

/** Rounded, without a prefix, for units that take none: "-3.01 dB", "-45°". */
export function plain(value: number, unit: string, digitsShown = 4): string {
  // An angle or level this small is only rounding.
  return `${Math.abs(value) < 1e-9 ? 0 : Number(value.toPrecision(digitsShown))}${unit === "°" ? "" : " "}${unit}`;
}

/** A real, imaginary or complex number: "1 mS", "j628 µS" or "(1 + j0.628) mS". */
export function complex(re: number, im: number, unit: string, digitsShown = 4): string {
  // The smaller half is left out once it is only rounding.
  const least = 1e-12 * Math.max(Math.abs(re), Math.abs(im));
  if (Math.abs(im) <= least) return engineering(re, unit, digitsShown).trim();
  if (Math.abs(re) <= least) return `${im < 0 ? "-" : ""}j${engineering(Math.abs(im), unit, digitsShown).trim()}`;
  const exponent = 3 * Math.floor(Math.log10(Math.max(Math.abs(re), Math.abs(im))) / 3);
  const [, end = ""] = engineering(Number(`1e${exponent}`), unit).split(/^1(?=[e ])/);
  const digits = (v: number) => Number((v / 10 ** exponent).toPrecision(digitsShown));
  return `(${digits(re)} ${im < 0 ? "-" : "+"} j${digits(Math.abs(im))})${end.trimEnd()}`;
}

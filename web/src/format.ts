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

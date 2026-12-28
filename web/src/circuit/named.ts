// Common parts by name. Each fills in the numbers of a kind of part, so that they give
// about what its data sheet says, usually its typical values. Our models are simpler
// than real parts, so these are approximate, and a test checks how close they come.
import type { Kind } from "./drawing";
import { parseValue, splitSpec } from "./value";

export interface Named { readonly name: string; readonly what: string; readonly value: string }

export const NAMED_PARTS: Partial<Record<Kind, readonly Named[]>> = {
  D: [
    { name: "1N4148", what: "small and fast", value: "IS=2.5n N=1.75 RS=600m BV=100 TT=6n CJO=4p" },
    { name: "1N4001", what: "1 A rectifier", value: "IS=14n N=1.98 RS=34m BV=50 TT=4u CJO=26p VJ=0.35 M=0.44" },
    { name: "1N5819", what: "1 A Schottky", value: "IS=32u N=1.37 RS=51m BV=40 CJO=300p VJ=0.5 M=0.5" },
  ],
  Z: [
    { name: "1N4728A", what: "3.3 V, 1 W", value: "BV=3.3 IBV=76m IS=10f N=1 RS=2 CJO=300p" },
    { name: "1N4733A", what: "5.1 V, 1 W", value: "BV=5.1 IBV=49m IS=10f N=1 RS=2 CJO=200p" },
    { name: "1N4742A", what: "12 V, 1 W", value: "BV=12 IBV=21m IS=10f N=1 RS=5 CJO=100p" },
  ],
  E: [
    { name: "Red LED", what: "1.8 V", value: "IS=1e-18 N=1.8 RS=4 TT=20n CJO=30p" },
    { name: "Yellow LED", what: "2 V", value: "IS=1.5e-20 N=1.85 RS=5 TT=20n CJO=30p" },
    { name: "Green LED", what: "2.2 V", value: "IS=1e-21 N=1.9 RS=5 TT=20n CJO=30p" },
    { name: "Blue LED", what: "3 V", value: "IS=1e-28 N=1.9 RS=8 TT=20n CJO=60p" },
  ],
  Q: [
    { name: "2N3904", what: "small signals", value: "IS=6.7f BF=200 BR=1 TF=400p TR=250n CJE=4.5p CJC=3.6p" },
    { name: "2N2222A", what: "up to 800 mA", value: "IS=14f BF=200 BR=5 TF=450p TR=100n CJE=22p CJC=7.3p" },
    { name: "BC547B", what: "small signals", value: "IS=17f BF=290 BR=5 TF=500p TR=100n CJE=9p CJC=3.5p" },
  ],
  B: [
    { name: "2N3906", what: "small signals", value: "IS=5f BF=180 BR=4 TF=600p TR=100n CJE=8p CJC=4.5p" },
    { name: "BC557B", what: "small signals", value: "IS=24f BF=290 BR=5 TF=1n TR=100n CJE=10p CJC=6p" },
  ],
  M: [
    { name: "2N7000", what: "up to 200 mA", value: "VTO=2.1 KP=100m LAMBDA=0.01 CGS=20p CGD=4p" },
    { name: "IRF540N", what: "power, 33 A", value: "VTO=3 KP=4 LAMBDA=0.01 CGS=1.9n CGD=250p" },
  ],
  P: [
    { name: "BS250", what: "up to 230 mA", value: "VTO=-2 KP=15m LAMBDA=0.01 CGS=50p CGD=10p" },
    { name: "IRF9540N", what: "power, 23 A", value: "VTO=-3 KP=1.5 LAMBDA=0.01 CGS=1.1n CGD=400p" },
  ],
  // The output limits are those with the supply that is named. The output resistances of the LM358 and the NE5532 are
  // estimates: the tables of their data sheets leave them out. So is the current of the TL072.
  X: [
    { name: "LM741", what: "the classic, on ±15 V", value: "GAIN=200k LOW=-14 HIGH=14 GBW=1meg SR=500k ROUT=75 IMAX=25m VOS=1m" },
    { name: "LM358", what: "on a single 5 V", value: "GAIN=100k LOW=5m HIGH=3.5 GBW=700k SR=300k ROUT=300 IMAX=30m VOS=3m" },
    { name: "TL072", what: "fast, on ±15 V", value: "GAIN=200k LOW=-13.5 HIGH=13.5 GBW=3meg SR=13meg ROUT=125 IMAX=40m VOS=3m" },
    { name: "NE5532", what: "for audio, on ±15 V", value: "GAIN=100k LOW=-13 HIGH=13 GBW=10meg SR=9meg ROUT=10 IMAX=38m VOS=500u" },
  ],
};

/** An op-amp keeps its name with other output limits: those depend on its supply. */
const numbers = (kind: Kind, value: string): string | undefined =>
  splitSpec(kind, value)?.texts.filter((_, i) => kind !== "X" || i < 1 || i > 2).map((text) => String(parseValue(text))).join();

/** The common part with these numbers, if there is one. */
export function namedPart(kind: Kind, value: string): Named | undefined {
  const mine = numbers(kind, value);
  return NAMED_PARTS[kind]?.find((part) => numbers(kind, part.value) === mine);
}

/** The colour an LED glows in. More volts make a photon of more energy: red, yellow,
 *  green, blue. forward: volts at 10 mA. */
export function ledColour(value: string): string {
  const [is = 1e-18, n = 1.8] = (splitSpec("E", value)?.texts ?? []).map(parseValue);
  const forward = n * 0.025865 * Math.log(10e-3 / is);
  return forward < 1.85 ? "#e8412f" : forward < 2.05 ? "#eda100" : forward < 2.6 ? "#2fae55" : "#3b82ff";
}

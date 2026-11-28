import { createSignal } from "solid-js";
import { animate, createNodeRef } from "@pocketjs/framework/animation";
import { after, idiv, imod, type i32 } from "@pocketjs/framework/solid/std";

export interface HeroViewProps {
  actionLabel: string;
  compact: boolean;
  deviceLabel: string;
  headline: string;
  largeLayout: boolean;
  onAction?: (count: i32) => void;
  presentationHz: i32;
  runtimeLabel: string;
  spinnerDelay: i32;
}

/** Each mounted Hero owns the same state in the JavaScript guest and MicroTS. */
export function createHero(underlineWidth: i32, offsetStep: i32, spinnerDelay: i32) {
  const [count, setCount] = createSignal<i32>(0);
  const [spinnerFrame, setSpinnerFrame] = createSignal<i32>(0);
  const underline = createNodeRef();

  function underlineOffset(): i32 {
    return imod(count(), 8) * offsetStep;
  }

  async function advanceSpinner(delay: i32): Promise<void> {
    // nano7g: the spinner turns while the underline grows (150 ms delay +
    // 700 ms) and then stops; frame -1 shows the done mark. Upstream spins
    // forever.
    const steps: i32 = idiv(900 as i32, delay) + 1;
    for (let step: i32 = 0; step < steps; step++) {
      await after(delay);
      setSpinnerFrame(imod(spinnerFrame() + 1, 8));
    }
    setSpinnerFrame(-1);
  }

  function mountHero(): void {
    animate(underline, "width", underlineWidth, { dur: 700 as i32, easing: "out", delay: 150 as i32 });
    advanceSpinner(spinnerDelay);
  }

  function press(): void {
    setCount(count() + 1);
  }

  return { count, spinnerFrame, underlineOffset, underline, mountHero, press };
}

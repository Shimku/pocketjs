import { defineHostConfig } from "@pocketjs/framework/host-config";

export default defineHostConfig({
  host: "nano7g",
  app: {
    id: "dev.pocket-nexus.solid.aot.lab.nano7g",
    title: "PocketJS: Solid AOT Feature Lab (iPod nano 7G)",
    version: "0.6.0",
    entry: "main.tsx",
    output: "nano7g-solid-aot-lab-main",
    framework: "solid",
    viewport: { fixed: { logical: [480, 272], presentation: "fit" } },
    features: ["text.glyphs.baked", "input.buttons"],
    aot: true,
    model: "compiled",
  },
});

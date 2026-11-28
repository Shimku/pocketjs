import { defineHostConfig } from "@pocketjs/framework/host-config";

export default defineHostConfig({
  host: "nano7g",
  app: {
    id: "dev.pocket-nexus.gba.hero.nano7g",
    title: "PocketJS: GBA MicroTS Hero (iPod nano 7G)",
    version: "0.6.0",
    entry: "main.tsx",
    output: "nano7g-gba-hero-main",
    framework: "solid",
    viewport: { fixed: { logical: [240, 160], presentation: "fit" } },
    features: ["text.glyphs.baked", "input.buttons"],
    aot: true,
    model: "compiled",
    tickHz: 30,
  },
});

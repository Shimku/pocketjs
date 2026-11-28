import { defineHostConfig } from "@pocketjs/framework/host-config";

export default defineHostConfig({
  host: "nano7g",
  app: {
    id: "dev.pocket-nexus.hero.nano7g",
    title: "PocketJS: Hero (iPod nano 7G)",
    version: "0.15.0",
    entry: "main.tsx",
    output: "nano7g-hero-main",
    framework: "solid",
    viewport: { fixed: { logical: [480, 272], presentation: "fit" } },
    features: ["text.glyphs.baked", "input.buttons"],
    aot: true,
    model: "compiled",
  },
});

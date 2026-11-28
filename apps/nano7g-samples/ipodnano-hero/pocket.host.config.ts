import { defineHostConfig } from "@pocketjs/framework/host-config";

export default defineHostConfig({
  host: "nano7g",
  app: {
    id: "dev.pocket-nexus.ipodnano.hero.nano7g",
    title: "PocketJS: iPod nano MicroTS Hero (iPod nano 7G)",
    version: "0.6.0",
    entry: "main.tsx",
    output: "nano7g-ipodnano-hero-main",
    framework: "solid",
    viewport: { fixed: { logical: [176, 132], presentation: "fit" } },
    features: ["text.glyphs.baked", "input.buttons"],
    aot: true,
    model: "compiled",
  },
});

import { defineHostConfig } from "@pocketjs/framework/host-config";

export default defineHostConfig({
  host: "nano7g",
  app: {
    id: "dev.pocket-nexus.nano7g.hero",
    title: "PocketJS: iPod nano 7G MicroTS Hero",
    version: "0.1.0",
    entry: "main.tsx",
    output: "nano7g-hero-main",
    framework: "solid",
    viewport: { fixed: { logical: [240, 432], presentation: "native" } },
    features: ["text.glyphs.baked", "input.touch"],
    aot: true,
    model: "compiled",
  },
});

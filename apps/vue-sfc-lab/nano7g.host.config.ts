import { defineHostConfig } from "@pocketjs/framework/host-config";

export default defineHostConfig({
  host: "nano7g",
  app: {
    id: "dev.pocket-nexus.vue.sfc.lab.nano7g",
    title: "PocketJS: Vue SFC Feature Lab (iPod nano 7G)",
    version: "0.6.0",
    entry: "main.ts",
    output: "nano7g-vue-sfc-lab-main",
    framework: "vue-vapor",
    viewport: { fixed: { logical: [480, 272], presentation: "fit" } },
    features: ["text.glyphs.baked", "input.buttons"],
    aot: true,
    model: "rust",
  },
});

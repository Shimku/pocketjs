import { defineHostConfig } from "../../../framework/src/host-config.ts";
import { linuxProgramProfile } from "../pocket.host.config.ts";
import { parsePocketProfile } from "../../../framework/src/profile.ts";
import profile from "./openmoko-freerunner.host.json" with { type: "json" };

linuxProgramProfile(parsePocketProfile(profile));

/** Host export only: tools/packaging/linux-armv4t/build.sh compiles the
 * program for ARMv4T with its own toolchain. */
export default defineHostConfig({ host: "./openmoko-freerunner.host.json" });

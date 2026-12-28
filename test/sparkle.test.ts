// SPDX-License-Identifier: AGPL-3.0-or-later
// The switch "Sparkle filter" (view/sparkle.h): sparkles go, a good picture and a bad one stay as they came.
// Run: from a tinkerglass checkout with this mod in mods-external/open_ofdm: tsx --test mods-external/open_ofdm/test/sparkle.test.ts
import assert from "node:assert/strict";
import { execFileSync, spawnSync } from "node:child_process";
import { rmSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { tmpDir } from "../../../host/leftovers.ts";
import { linuxC } from "../../../host/testing.ts";

const { after, before, test } = linuxC;

const DIR = resolve(dirname(fileURLToPath(import.meta.url)));
const BIN = tmpDir("tg-ofdm-sparkle-");

before(() => {
  execFileSync("cc", [
    "-O2", "-ffast-math", "-Wall", "-Wextra", "-std=gnu11", "-D_GNU_SOURCE", "-I", join(DIR, "../view"), "-I", DIR,
    "-o", join(BIN, "sparkle_test"), join(DIR, "sparkle_test.c"),
    ...["ofdm_blocks.c", "ofdm_tables.c"].map((f) => join(DIR, "../view", f)), "-lm",
  ], { stdio: "inherit" });
});
after(() => rmSync(BIN, { recursive: true, force: true }));

test("sparkles go, a good picture and a bad one stay as they came", () => {
  const r = spawnSync(join(BIN, "sparkle_test"), { encoding: "utf8", timeout: 60_000 });
  assert.equal(r.status, 0, `the C test failed:\n${r.stdout ?? ""}${r.stderr ?? ""}`);
});

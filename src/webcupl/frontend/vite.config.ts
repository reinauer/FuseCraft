// SPDX-License-Identifier: BSD-2-Clause
import { defineConfig } from 'vite';
import { readFileSync } from 'node:fs';

// The CMake project version is authoritative for every FuseCraft application.
const project = readFileSync(new URL('../../../CMakeLists.txt', import.meta.url), 'utf8');
const version = project.match(/project\(fusecraft\s+VERSION\s+([0-9.]+)/)?.[1];
if (!version) throw new Error('Missing FuseCraft project version in CMakeLists.txt');

export default defineConfig(({ mode }) => ({
  base: './',
  define: {
    __FUSECRAFT_VERSION__: JSON.stringify(version),
    __FUSECRAFT_BROWSER__: mode === 'browser',
  },
  build: { emptyOutDir: true, chunkSizeWarningLimit: 4500 },
}));

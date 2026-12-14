#!/usr/bin/env node
//
// RPiLEDConfig - app
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the Apache License, Version 2.0 - see LICENSE
//
/**
 * Checks that every stated version agrees: package.json, package-lock.json,
 * app.json, android/app/build.gradle, the root LLMS.yaml's project version
 * and the git tag. The daemon's CMake checks its own against the same LLMS.yaml.
 *
 * `android.versionCode` must be major*10000 + minor*100 + patch: Android
 * compares only that integer and ignores the version name.
 */
import { readFileSync } from 'node:fs';
import { execSync } from 'node:child_process';

const read = (path) => JSON.parse(readFileSync(new URL(`../${path}`, import.meta.url), 'utf8'));

const pkg = read('package.json');
const app = read('app.json');
const problems = [];

if (pkg.version !== app.version) {
  problems.push(`package.json says ${pkg.version}, app.json says ${app.version}`);
}

// `npm install` rewrites the lockfile's version only when something else changes.
let lock;
try {
  lock = read('package-lock.json');
} catch {
  lock = undefined;
}
if (lock && lock.version !== pkg.version) {
  problems.push(`package-lock.json says ${lock.version}, package.json says ${pkg.version} (run npm install)`);
}

// android/app/build.gradle is checked in: its versionName is the version, and its
// versionCode major*10000 + minor*100 + patch.
const [major, minor, patch] = app.version.split('.').map(Number);
const expectedCode = major * 10000 + minor * 100 + patch;
const gradle = readFileSync(new URL('../android/app/build.gradle', import.meta.url), 'utf8');
const gradleName = /versionName\s+"([^"]+)"/.exec(gradle)?.[1];
const gradleCode = Number(/versionCode\s+(\d+)/.exec(gradle)?.[1]);
if (gradleName !== app.version || gradleCode !== expectedCode) {
  problems.push(
    `android/app/build.gradle says ${gradleName ?? 'unset'} (versionCode ${Number.isNaN(gradleCode) ? 'unset' : gradleCode}); expected ${app.version} (${expectedCode})`,
  );
}

// The root LLMS.yaml's project version is the first `version:` indented two spaces, under
// `project:`; a dependency's version is indented further and is not matched.
const llms = readFileSync(new URL('../../LLMS.yaml', import.meta.url), 'utf8');
const llmsVersion = /^ {2}version: "(\d+\.\d+\.\d+)"$/m.exec(llms)?.[1];
if (llmsVersion !== pkg.version) {
  problems.push(llmsVersion ? `../LLMS.yaml says ${llmsVersion}, package.json says ${pkg.version}` : `../LLMS.yaml has no project version line`);
}

if (!/^\d+\.\d+\.\d+$/.test(pkg.version)) problems.push(`${pkg.version} is not a bare x.y.z version`);

// Checked only when this commit is tagged.
let tag;
try {
  tag = execSync('git describe --tags --exact-match', { stdio: ['ignore', 'pipe', 'ignore'] })
    .toString()
    .trim();
} catch {
  tag = undefined;
}
if (tag && tag !== pkg.version) {
  problems.push(`this commit is tagged ${tag} but package.json says ${pkg.version}`);
}

if (problems.length > 0) {
  console.error('Version mismatch:');
  for (const problem of problems) console.error(`  - ${problem}`);
  process.exit(1);
}

console.log(`${pkg.version} (versionCode ${expectedCode})${tag ? `, tagged ${tag}` : ''}: consistent`);

import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import { createRequire } from "node:module";
import test from "node:test";

// Optional real-browser regression: use an existing Playwright installation.
const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_MODULE || "playwright");
const assets = new Map(await Promise.all(["index.html", "style.css", "app.mjs", "ble.mjs"].map(async (name) =>
  [name, await readFile(new URL(`./dist/${name}`, import.meta.url))])));

test("the cockpit stays inside the visible viewport through shrink, restore, rotation and larger text", async () => {
  const browser = await chromium.launch({ headless: true });
  try {
    for (const [width, height, font] of [[844, 390, 16], [844, 390, 24], [667, 375, 16], [640, 240, 24], [390, 844, 24], [320, 480, 24]]) {
      const context = await browser.newContext({ viewport: { width, height }, isMobile: true, hasTouch: true, serviceWorkers: "block" });
      try {
        await context.route("https://mini-skidi.test/**", (route) => {
          const name = new URL(route.request().url()).pathname.slice(1) || "index.html";
          const body = assets.get(name);
          return body ? route.fulfill({ body, contentType: name.endsWith("html") ? "text/html" : name.endsWith("css") ? "text/css" : "text/javascript" }) : route.fulfill({ status: 404 });
        });
        await context.addInitScript(() => {
          const viewport = Object.assign(new EventTarget(), {
            width: innerWidth, height: innerHeight, offsetLeft: 0, offsetTop: 0, scale: 1,
          });
          Object.defineProperty(window, "visualViewport", { value: viewport });
          window.setTestViewport = (values, event = "resize") => {
            Object.assign(viewport, values);
            viewport.dispatchEvent(new Event(event));
          };
        });
        const page = await context.newPage();
        await page.goto("https://mini-skidi.test/");
        await page.evaluate((font) => {
          document.documentElement.style.fontSize = `${font}px`;
          setTestViewport({ width: innerWidth, height: innerHeight });
        }, font);
        const longestReadouts = async () => page.evaluate(() => {
          document.getElementById("connection").textContent = "Bluetooth csatlakoztatva";
          document.getElementById("drive-value").textContent = "Bal -100 % · Jobb -100 %";
          for (const name of ["arm", "bucket", "fork"]) document.getElementById(`${name}-value`).textContent = "-100 %";
        });

        const check = async (label) => {
          const result = await page.evaluate(() => {
            const viewport = window.visualViewport;
            const selectors = "main,.topbar,.control-layout,.motor-controls,.servo-controls,.center-controls,.utilities,.track,.stick-name,.stick-value,#stop";
            const outside = [...document.querySelectorAll(selectors)].filter((element) => {
              const r = element.getBoundingClientRect();
              return r.left < viewport.offsetLeft - 1 || r.top < viewport.offsetTop - 1 ||
                r.right > viewport.offsetLeft + viewport.width + 1 || r.bottom > viewport.offsetTop + viewport.height + 1;
            }).map((element) => element.id || element.className || element.tagName);
            const tracks = [...document.querySelectorAll(".track")].map((track) => {
              const knob = track.querySelector(".knob");
              const r = track.getBoundingClientRect();
              return { id: track.id, width: r.width, height: r.height, knob: knob.offsetWidth,
                travelX: track.clientWidth - knob.offsetWidth, travelY: track.clientHeight - knob.offsetHeight };
            });
            const main = document.querySelector("main").getBoundingClientRect();
            return { outside, tracks, main: { x: main.x, y: main.y, width: main.width, height: main.height }, viewport: {
              x: viewport.offsetLeft, y: viewport.offsetTop, width: viewport.width, height: viewport.height,
            } };
          });
          const name = `${width}×${height}, font ${font}, ${label}`;
          assert.deepEqual(result.outside, [], name);
          for (const key of ["x", "y", "width", "height"]) assert.ok(Math.abs(result.main[key] - result.viewport[key]) < 1, `${name}: main ${key}`);
          for (const track of result.tracks) {
            assert.ok(track.travelY > 0, `${name}: ${track.id} vertical travel`);
            if (track.id === "drive-track") {
              assert.ok(track.travelX > 0, `${name}: drive horizontal travel`);
              assert.ok(Math.abs(track.width - track.height) < 1, `${name}: drive stays circular`);
            }
          }
          if (width === 844 && height === 390 && font === 16 && label === "initial") {
            assert.equal(result.tracks[0].knob, result.tracks[1].knob, "the drive pad must not change the normal knob size");
          }
        };

        await check("initial");
        await page.evaluate(() => setTestViewport({ width: innerWidth, height: innerHeight * .9 }));
        await check("ten percent clipped by browser chrome");
        await longestReadouts();
        await check("connected with full-speed readouts and browser chrome");
        await page.evaluate(() => {
          setTestViewport({ offsetTop: innerHeight * .1 }, "scroll");
          document.querySelector('[aria-labelledby="diagnosis"]').open = true;
        });
        await check("visible viewport offset and open diagnostics");
        await page.evaluate(() => {
          setTestViewport({ width: innerWidth, height: innerHeight, offsetTop: 0 });
          dispatchEvent(new PageTransitionEvent("pageshow", { persisted: true }));
        });
        await check("restored PWA page");
        await page.setViewportSize({ width: height, height: width });
        await page.evaluate(() => setTestViewport({ width: innerWidth, height: innerHeight * .9 }));
        await check("rotated with browser chrome");
        await page.setViewportSize({ width, height });
        await page.evaluate(() => setTestViewport({ width: innerWidth, height: innerHeight }));
        await check("rotated back");
      } finally { await context.close(); }
    }
  } finally { await browser.close(); }
});

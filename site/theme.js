"use strict";
// Runs before the first paint: dark, unless the visitor chose light.
const root = document.documentElement;
root.classList.add("js");
try { if (localStorage.theme === "light") root.dataset.theme = "light"; } catch {}

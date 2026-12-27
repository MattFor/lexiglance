"use strict";
// Runs before the first paint: dark, unless the visitor chose light.
const root = document.documentElement;
root.classList.add("js");
// The browser fills the empty window in the colour that the meta tag names, before the styles are here.
try { if (localStorage.theme === "light") root.dataset.theme = document.querySelector("meta[name=color-scheme]").content = "light"; } catch {}

"use strict";
const $ = id => document.getElementById(id);
const popup = $("popup"), english = $("english"), sentence = $("sentence");
let sample = document.querySelector(".sample:not([hidden])"), held = false;

// Marks as many characters as the program matched, and shows the popup that it drew for them.
function look(word) {
  sample.querySelectorAll(".on").forEach(part => part.classList.remove("on"));
  let left = +word.dataset.n;
  for (let part = word; part && left > 0; part = part.nextElementSibling) {
    if (part.tagName !== "BR") { part.classList.add("on"); left -= part.textContent.length; }
  }
  popup.src = `img/popup/${word.dataset.p}.webp`;
  popup.height = word.dataset.h;
  $("said").textContent = word.dataset.alt;
}

function translate() {
  const shown = held || sentence.getAttribute("aria-pressed") === "true";
  english.replaceChildren();
  if (!shown) return;
  const by = document.createElement("small");
  by.textContent = `Translated offline by ${sample.dataset.model}, not edited`;
  english.append(sample.dataset.en, by);
}

function change(language) {
  sample.hidden = true;
  sample = $(language);
  sample.hidden = false;
  document.querySelectorAll("#langs button").forEach(b => b.setAttribute("aria-pressed", b.dataset.for === language));
  popup.style.visibility = "hidden";
  look(sample.querySelector("[data-first]"));
  translate();
}

// The other popups of a language load after its first one.
popup.addEventListener("load", () => {
  popup.style.visibility = "";
  if (sample.dataset.ready) return;
  sample.dataset.ready = 1;
  sample.querySelectorAll("button").forEach(b => { new Image().src = `img/popup/${b.dataset.p}.webp`; });
});
document.querySelectorAll(".sample button").forEach(word => {
  for (const event of ["pointerenter", "focus", "click"]) word.addEventListener(event, () => look(word));
});
document.querySelectorAll("#langs button").forEach(b => b.addEventListener("click", () => change(b.dataset.for)));
sentence.addEventListener("click", () => {
  sentence.setAttribute("aria-pressed", sentence.getAttribute("aria-pressed") !== "true");
  translate();
});
for (const [event, down] of [["keydown", true], ["keyup", false]]) {
  addEventListener(event, e => { if (e.code === "ShiftLeft" && !e.repeat) { held = down; translate(); } });
}
addEventListener("blur", () => { if (held) { held = false; translate(); } });
change(sample.id);

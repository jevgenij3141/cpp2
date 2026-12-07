"use strict";

const button = document.querySelector("#increment");
const output = document.querySelector("#count");
let count = 0;

button.addEventListener("click", () => {
    count += 1;
    output.value = String(count);
});

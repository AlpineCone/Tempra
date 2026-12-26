// What the program can ask of the page.
export default (web) => {
  document.body.innerHTML = `
    <style>
      body { display: grid; grid-template-columns: 1fr 1fr; background: white; color: black; font: 18px/1.6 sans-serif; }
      textarea { border: 0; padding: 1em; background: #eee; color: black; font: 16px/1.6 monospace; resize: none; }
      main { padding: 0 1em; overflow-y: auto; }
    </style>
    <textarea spellcheck="false"># Hello

Write *something* here.</textarea>
    <main></main>`;
  const input = document.querySelector("textarea");
  const output = document.querySelector("main");
  const encoder = new TextEncoder();
  return {
    inputSize: () => encoder.encode(input.value).length,
    readInput: (place, size) => web.putText(input.value, place, size),
    showHtml(text, length) {
      output.innerHTML = web.text(text, length);
    },
    whenTyped(callback) {
      web.stayAlive(); // The program goes on after main.
      input.addEventListener("input", () => web.call(callback));
    },
  };
};

// Functions for javaScript.tempra.
export default async (web) => {
  await Promise.resolve();
  return {
    joined(text, length, place, size) {
      return web.putText(`${web.text(text, length)}, äö and 🦀`, place, size);
    },
    lengthOf: (text) => web.text(text).length,
    makeList: () => web.keep([]),
    addTo(list, number) {
      web.get(list).push(number);
    },
    sumOf: (list) => web.get(list).reduce((sum, one) => sum + one, 0),
    release: (list) => web.release(list),
    later(callback, data, time) {
      web.stayAlive();
      setTimeout(() => {
        web.call(callback, data, web.exports.twice(time));
        web.letEnd();
      }, time);
    },
  };
};

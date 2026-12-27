/* These pages say where to go to host.js, which knows the tab's address and
 * history: links with data-go, forms, and the page's title. */
const go = url => parent.postMessage({ kestrel: "nav", url }, "*");
const titled = t => { document.title = t; parent.postMessage({ kestrel: "title", title: t }, "*"); };
addEventListener("click", e => {
    const a = e.target.closest("a[data-go]");
    if (a) e.preventDefault(), go(a.dataset.go);
});

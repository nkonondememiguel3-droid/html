/*
 * style_ua.c - the user-agent stylesheet: HTML's default rendering,
 * after the HTML Standard's "Rendering" section, trimmed to what the
 * engine supports. It must not use sibling combinators or structural
 * pseudo-classes, so author changes never force restyling siblings
 * because of it.
 */
#include <stddef.h>

const char style_ua_css[] =
    "html, address, blockquote, body, center, dialog, div, figure,\n"
    "figcaption, footer, form, header, hr, legend, listing, main, p,\n"
    "plaintext, pre, search, xmp, article, aside, h1, h2, h3, h4, h5, h6,\n"
    "hgroup, nav, section, dl, dd, dt, ol, ul, menu, details, summary,\n"
    "fieldset, table, thead, tbody, tfoot, tr, caption, optgroup\n"
    "  { display: block }\n"
    "li { display: list-item }\n"
    "td, th { display: inline-block }\n"
    "head, script, style, title, meta, link, base, template, datalist,\n"
    "param, rp, area, [hidden] { display: none }\n"
    "button, input, select, textarea, img, video, canvas, meter, progress\n"
    "  { display: inline-block }\n"
    "\n"
    "body { margin: 8px }\n"
    "p, dl, ul, ol, menu, pre, listing, xmp, plaintext { margin: 1em 0 }\n"
    "blockquote, figure { margin: 1em 40px }\n"
    "dd { margin-left: 40px }\n"
    "ul, ol, menu { padding-left: 40px }\n"
    "ol { list-style-type: decimal }\n"
    "ul ul, ol ul { list-style-type: circle }\n"
    "ul ul ul, ol ul ul { list-style-type: square }\n"
    "h1 { font-size: 2em; margin: 0.67em 0 }\n"
    "h2 { font-size: 1.5em; margin: 0.83em 0 }\n"
    "h3 { font-size: 1.17em; margin: 1em 0 }\n"
    "h4 { font-size: 1em; margin: 1.33em 0 }\n"
    "h5 { font-size: 0.83em; margin: 1.67em 0 }\n"
    "h6 { font-size: 0.67em; margin: 2.33em 0 }\n"
    "h1, h2, h3, h4, h5, h6, th, b, strong { font-weight: bold }\n"
    "b, strong { font-weight: bolder }\n"
    "i, em, cite, var, dfn, address { font-style: italic }\n"
    "u, ins { text-decoration: underline }\n"
    "s, del, strike { text-decoration: line-through }\n"
    "small, sub, sup { font-size: smaller }\n"
    "big { font-size: larger }\n"
    "center, th, caption { text-align: center }\n"
    "pre, code, kbd, samp, tt, listing, xmp, plaintext\n"
    "  { font-family: monospace }\n"
    "pre, listing, xmp, plaintext { white-space: pre }\n"
    "nobr { white-space: nowrap }\n"
    "mark { background-color: yellow; color: black }\n"
    "a:link { color: #0000ee; text-decoration: underline; cursor: pointer }\n"
    "hr { color: gray; border: 1px inset; margin: 0.5em auto }\n"
    "fieldset { margin: 0 2px; padding: 0.35em 0.75em 0.625em;\n"
    "           border: 2px groove #c0c0c0 }\n"
    "td, th { padding: 1px }\n"
    "\n"
    "button, input, select, textarea { font-size: 13.333px;\n"
    "  font-family: sans-serif; letter-spacing: normal }\n"
    "button { padding: 1px 6px; border: 2px outset #767676;\n"
    "  background-color: #efefef; color: black; cursor: default;\n"
    "  text-align: center }\n"
    "input, textarea, select { padding: 1px 2px; border: 2px inset #767676;\n"
    "  background-color: white; color: black; cursor: text }\n"
    "select { cursor: default }\n"
    "textarea { white-space: pre-wrap }\n"
    "button:disabled, input:disabled, select:disabled, textarea:disabled\n"
    "  { color: #6d6d6d; cursor: default }\n";

const size_t style_ua_css_len = sizeof style_ua_css - 1;

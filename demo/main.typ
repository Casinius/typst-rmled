#let purple = rgb("6750A4")
#let ink = rgb("1D1B20")
#let muted = rgb("69616F")
#let lavender = rgb("F3EDF7")

#set document(title: "A little space for good ideas", author: "Typst Studio")
#set page(
  paper: "a4",
  margin: (x: 22mm, top: 23mm, bottom: 22mm),
  header: text(size: 8pt, fill: muted)[
    #grid(columns: (1fr, auto), [TYPST STUDIO], [A FIELD GUIDE · 2026])
  ],
  footer: context text(size: 8pt, fill: muted)[
    #grid(columns: (1fr, auto), [Made with a little care.], [#counter(page).display("1") / 2])
  ],
)
#set text(font: "DejaVu Sans", size: 10pt, fill: ink)
#set par(leading: 0.7em, spacing: 1em)
#set heading(numbering: none)
#show heading.where(level: 1): set text(size: 16pt, fill: purple)
#show heading.where(level: 2): set text(size: 11pt, weight: "bold")
#show raw: set text(font: "DejaVu Sans Mono", size: 8.5pt)

#v(5mm)
#text(size: 8pt, weight: "bold", fill: purple, tracking: 1.4pt)[01 / THE WRITING ROOM]
#v(4mm)
#text(size: 30pt, weight: "bold", tracking: -1pt)[
  Make room for\
  good ideas.
]
#v(3mm)
#text(size: 11pt, fill: muted)[
  A quiet workspace. A clear thought. A beautifully set page.
]
#v(5mm)
#line(length: 100%, stroke: 0.8pt + rgb("D8CDE6"))
#v(2mm)

= A calmer way to write <writing-room>

Welcome to *Typst Studio*: a small, thoughtful space for turning
plain text into something worth sharing. Keep your words on the
left and your finished pages on the right. Let the idea lead.

Write a paragraph, add a heading, and compile. The page takes shape
as you work, with typography, equations, and tables all speaking
the same visual language.

== Small details, a better rhythm <details>

- An outline that keeps the whole document within reach.
- A source editor with space to think and room to revise.
- A preview that shows the page as your reader will see it.

= A thought, precisely expressed <equation>

Some ideas are best told in symbols. A simple relationship can
carry a whole story:

#block(width: 100%, fill: lavender, radius: 4pt, inset: 12pt)[
  $ "clarity" = "care" + "focus" + "a little space" $
]

#v(1mm)
#table(
  columns: (1fr, 2fr),
  inset: 8pt,
  stroke: 0.5pt + rgb("DDD5E6"),
  fill: (_, y) => if y == 0 { lavender },
  table.header([*A simple ingredient*], [*What it makes possible*]),
  [Structure], [A reader who always knows where to go.],
  [White space], [A moment to pause between good ideas.],
  [Consistency], [A document that feels considered.],
)

#pagebreak()

#text(size: 8pt, weight: "bold", fill: purple, tracking: 1.4pt)[02 / FROM DRAFT TO DOCUMENT]
#v(4mm)
#text(size: 26pt, weight: "bold", tracking: -0.7pt)[Find your flow.]
#v(2mm)
#text(size: 11pt, fill: muted)[A few familiar steps, with a little less friction.]
#v(5mm)
#line(length: 100%, stroke: 0.8pt + rgb("D8CDE6"))

= Start with the words <workflow>

1. *Open a document.* Bring an existing Typst file, or make this
   little guide your own.
2. *Shape the idea.* Use headings, emphasis, lists, and equations
   to give the document a clear rhythm.
3. *Compile and look closer.* Check the page, adjust the details,
   and follow any diagnostics back to the source.
4. *Share the result.* Save the source and export a PDF when it
   feels ready.

= A few lines go a long way <source-example>

Typst keeps the source readable. Headings start with an equals
sign, asterisks add emphasis, and a little code opens up a world
of possibilities.

#block(width: 100%, fill: lavender, radius: 4pt, inset: 14pt)[
  ```typ
  = A fresh beginning

  Good ideas deserve *a little space*.

  $ A = pi r^2 $
  ```
]

== Leave yourself a signpost <signposts>

Labels make a growing document easier to explore. Give important
sections a name, then use the Labels tab to find them again.
You can also link to #link(<writing-room>)[A calmer way to write]
from anywhere in the text.

= Make something worth keeping <next-steps>

A research note, a class handout, a letter, a first draft of
something bigger: start with what matters to you. The tools
should make it easier to give that thought a finished form.

#v(7mm)
#block(width: 100%, inset: (left: 14pt, y: 4pt), stroke: (left: 2pt + purple))[
  #text(size: 13pt, fill: purple)[
    The best place to begin is a blank page.\
    The next best place is right here.
  ]
]

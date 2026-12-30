import { defaultKeymap, history, historyKeymap } from '@codemirror/commands';
import { HighlightStyle, StreamLanguage, syntaxHighlighting } from '@codemirror/language';
import { setDiagnostics, type Diagnostic } from '@codemirror/lint';
import { EditorState } from '@codemirror/state';
import { drawSelection, EditorView, keymap, lineNumbers } from '@codemirror/view';
import { tags } from '@lezer/highlight';
import type { Problem } from './engine';

const language = StreamLanguage.define<null>({
  token(stream) {
    if (stream.match(/#.*/)) return 'comment';
    if (stream.match(/\d+(\.\d+)?(e[+-]?\d+)?/)) return 'number';
    if (stream.match(/(input|signal|label|at|delay|adjusted|if|then|else|and|or|not)\b/)) return 'keyword';
    if (stream.match(/lead(?=\()/)) return 'invalid';
    if (stream.match(/[A-Za-z_]\w*(?=\()/)) return 'propertyName';
    if (stream.match(/[A-Za-z_]\w*/)) return 'variableName';
    stream.next();
    return null;
  },
  languageData: { commentTokens: { line: '#' } },
});

const colours = HighlightStyle.define([
  { tag: tags.comment, color: 'var(--quiet)' },
  { tag: tags.keyword, color: 'var(--ink)', fontWeight: '700' },
  { tag: tags.propertyName, color: 'var(--past-text)' },
  { tag: tags.invalid, color: 'var(--future-text)' },
  { tag: tags.number, color: 'var(--ink)' },
]);

export class Editor {
  readonly view: EditorView;
  constructor(parent: HTMLElement, source: string, changed: (source: string) => void) {
    this.view = new EditorView({
      parent,
      state: EditorState.create({
        doc: source,
        extensions: [
          lineNumbers(), history(), drawSelection(), language, syntaxHighlighting(colours),
          // Tab is left alone, so the keyboard can leave the editor.
          keymap.of([...defaultKeymap, ...historyKeymap]),
          EditorView.lineWrapping,
          EditorView.contentAttributes.of({ 'aria-labelledby': 'formula-title', spellcheck: 'false', autocapitalize: 'off' }),
          EditorView.updateListener.of((u) => { if (u.docChanged) changed(u.state.doc.toString()); }),
        ],
      }),
    });
  }
  get source() { return this.view.state.doc.toString(); }
  set source(text: string) {
    this.view.dispatch({ changes: { from: 0, to: this.view.state.doc.length, insert: text } });
  }
  mark(problems: Problem[]) {
    const size = this.view.state.doc.length;
    const marks: Diagnostic[] = problems.map((p) => ({
      from: Math.min(p.from, size), to: Math.min(Math.max(p.to, p.from), size), severity: 'error', message: p.message,
    }));
    this.view.dispatch(setDiagnostics(this.view.state, marks));
  }
  apply(p: Problem) {
    this.view.dispatch({ changes: { from: p.from, to: p.to, insert: p.fix } });
  }
}

// テスト用の PDF を作る： mutool run scripts/make_samples.js フォントのフォルダ 出力フォルダ
function hex(font, text) {
  var out = "<";
  for (var i = 0; i < text.length; i++)
    out += ("000" + font.encodeCharacter(text.charCodeAt(i)).toString(16)).slice(-4);
  return out + ">";
}
function utf16(text) {
  var out = "<";
  for (var i = 0; i < text.length; i++) out += ("000" + text.charCodeAt(i).toString(16)).slice(-4);
  return out + ">";
}
var dir = scriptArgs[0], dest = scriptArgs[1];

var doc = new PDFDocument();
var font = new Font("BIZUDGothic", dir + "/BIZUDGothic-Regular.ttf");
var page = doc.addPage([0, 0, 595, 842], 0, { Font: { F0: doc.addFont(font) } },
  "q 2 0 0 2 0 0 cm 20 250 240 150 re W n 0.8 0.2 0 0.1 k BT /F0 7 Tf 0.3 Tc 12 TL 30 380 Td " +
  hex(font, "一行目の文章です。") + " Tj T* " + hex(font, "これは二行目で、ABCと続きます。") + " Tj T* " +
  hex(font, "三行目の文章です。") + " Tj ET Q\n");
doc.insertPage(-1, page);
doc.subsetFonts();
doc.save(dest + "/single-bt.pdf", "compress");

doc = new PDFDocument();
page = doc.addPage([0, 0, 595, 842], 0, { Font: { F0: doc.addCJKFont(new Font("ja"), "ja", "H", "serif") } },
  "BT /F0 14 Tf 60 760 Td " + utf16("住所　東京都千代田区") + " Tj 0 -24 Td " +
  utf16("電話番号　非公開") + " Tj 200 24 Td " + utf16("右の列") + " Tj ET\n");
doc.insertPage(-1, page);
doc.save(dest + "/not-embedded.pdf", "compress");

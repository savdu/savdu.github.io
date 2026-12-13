// Printer-only endpoint: returns rows marked print = yes.
// Requires header  Authorization: Bearer <PRINTER_TOKEN>  (set PRINTER_TOKEN in Netlify env vars).
// Columns are found by header name, so order in the sheet doesn't matter.
// Required headers: id, name, content, print

const SHEET_ID = '1m3v5zNMl5Wi-lI881nvuAEoT-kt9rXPEh2DihJcIJRg';
const RANGE    = 'A:Z';

const json = (body, status = 200) =>
  new Response(JSON.stringify(body), {
    status,
    headers: { 'Content-Type': 'application/json', 'Cache-Control': 'no-store' }
  });

export default async (req) => {
  const token = process.env.PRINTER_TOKEN;
  const auth  = req.headers.get('authorization') || '';
  if (!token || auth !== `Bearer ${token}`) return json({ error: 'unauthorized' }, 401);

  try {
    const url = `https://sheets.googleapis.com/v4/spreadsheets/${SHEET_ID}/values/${RANGE}?key=${process.env.GOOGLE_SHEETS_API_KEY}`;
    const res = await fetch(url);
    if (!res.ok) throw new Error(`Sheets API error: ${res.status}`);

    const { values = [] } = await res.json();
    const [header = [], ...rows] = values;
    const col = Object.fromEntries(header.map((h, i) => [String(h).trim().toLowerCase(), i]));
    for (const k of ['id', 'name', 'content', 'print']) {
      if (!(k in col)) throw new Error(`missing column: ${k}`);
    }

    const cell = (row, k) => String(row[col[k]] ?? '').trim();
    const queue = rows
      .filter(r => cell(r, 'print').toLowerCase() === 'yes' && cell(r, 'id'))
      .map(r => ({ id: cell(r, 'id'), title: cell(r, 'name'), content: cell(r, 'content') }));

    return json(queue);
  } catch (err) {
    return json({ error: err.message }, 500);
  }
};

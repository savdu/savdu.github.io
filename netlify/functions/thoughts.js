const SHEET_ID = '1m3v5zNMl5Wi-lI881nvuAEoT-kt9rXPEh2DihJcIJRg';
const RANGE    = 'A:Z'; // read every column; the ones we need are found by header name below

export default async () => {
  try {
    const url = `https://sheets.googleapis.com/v4/spreadsheets/${SHEET_ID}/values/${RANGE}?key=${process.env.GOOGLE_SHEETS_API_KEY}`;
    const res  = await fetch(url);
    if (!res.ok) throw new Error(`Sheets API error: ${res.status}`);

    const { values = [] } = await res.json();
    const [headerRow = [], ...rows] = values;

    // find each column by its header in row 1, so the sheet's column order doesn't matter
    const headers = headerRow.map(h => h.trim().toLowerCase());
    const col = name => {
      const i = headers.indexOf(name);
      if (i === -1) throw new Error(`Column "${name}" not found in sheet header row`);
      return i;
    };
    const nameCol    = col('name');
    const publishCol = col('publish');
    const contentCol = col('content');

    const notes = rows
      .filter(row => row[nameCol]?.trim() && row[publishCol]?.trim().toLowerCase() === 'yes')
      .map(row => ({ title: row[nameCol].trim(), content: (row[contentCol] ?? '').trim() }));

    return new Response(JSON.stringify(notes), {
      headers: { 'Content-Type': 'application/json' }
    });
  } catch (err) {
    return new Response(JSON.stringify({ error: err.message }), {
      status: 500,
      headers: { 'Content-Type': 'application/json' }
    });
  }
};

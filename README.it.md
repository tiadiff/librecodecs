<p align="center"><img src="docs/logo.svg" width="112" alt=""></p>
<h1 align="center">LibreCodecs</h1>
<p align="center">I formati multimediali che Windows non conosce, nei programmi che usi già.</p>
<p align="center"><a href="README.md">English</a></p>

LibreCodecs insegna a Windows 10 e 11 ad aprire HEVC e HEIC, AV1, MPEG-2, ProRes, DTS e molti altri formati. Non
è un lettore: aggiunge i decoder nei punti in cui i programmi per Windows li cercano. Così il lettore
multimediale di Windows 11, Foto, Esplora file e gli altri programmi che si affidano a Windows funzionano e basta.

L'elenco dei formati, i dettagli e le prestazioni misurate sono nel [README in inglese](README.md).

## Installazione

1. Scarica `LibreCodecs-….zip` dall'[ultima versione](https://github.com/tiadiff/librecodecs/releases/latest).
2. Estrai l'archivio e avvia `install.cmd` nella nuova cartella.
3. Riavvia i programmi che devono usare i nuovi formati.

LibreCodecs non è firmato, perciò Windows chiede se vuoi davvero avviarlo: scegli *Esegui*, oppure *Ulteriori
informazioni* e poi *Esegui comunque*. Non lo chiede se prima di estrarre l'archivio spunti *Annulla blocco* nelle sue
proprietà. Il *Controllo intelligente delle app*, dove è attivo, blocca i programmi non firmati senza chiedere.

Servono Windows 11 a 64 bit, oppure Windows 10 dalla versione 1809, e un processore Intel o AMD. I test girano su
Windows 11 e su Windows Server 2022 e 2025: chi lo prova su Windows 10 ci faccia sapere com'è andata.

Per rimuovere LibreCodecs usa *Impostazioni > App*: non lascia tracce.

### Compilarlo da sé

Servono Git e [Visual Studio](https://visualstudio.microsoft.com) 2022 o successivo con *Sviluppo di applicazioni
desktop con C++*. In PowerShell, in una cartella senza spazi nel percorso:

```powershell
git clone https://github.com/tiadiff/librecodecs
cd librecodecs
.\build.ps1
.\dist\lcctl.exe install --all-users
```

Senza `--all-users` non serve un amministratore, ma nei programmi avviati come amministratore non funziona nulla.

## Buono a sapersi

**Le app dello Store**, compreso il lettore multimediale di Windows 11, accettano solo decoder contenuti in un
pacchetto. Quello di LibreCodecs non è firmato, perciò Windows lo installa solo con la *modalità sviluppatore*
attiva. Senza, tutto il resto funziona comunque.

**Le foto HEIC e AVIF** vengono aperte dalle *Estensioni per immagini HEIF* di Microsoft, se sono installate, con i
decoder di LibreCodecs al posto di quelli a pagamento dello Store. Quelle estensioni ignorano la trasparenza: se ti
serve, disinstallale da *Impostazioni > App* e le immagini le aprirà LibreCodecs da solo.

**Gli altri utenti del computer** possono usare i decoder dopo un'installazione con `install.cmd` o `--all-users`. Per
le app dello Store e le immagini ognuno deve eseguire una volta `lcctl install` nella cartella
`C:\Program Files\LibreCodecs`: Windows le gestisce separatamente per ogni utente.

## Cosa non funziona

- Le app dello Store accettano decoder altrui, ma non chi apre i file al posto di Windows. Perciò `.flv`, `.mxf`,
  `.ogv`, `.rm` e gli altri file che Windows non sa aprire funzionano solo nei programmi desktop, non nel lettore
  multimediale di Windows 11.
- Nei file che Windows apre da sé, l'H.264 resta al suo decoder, che non sa decodificare i 10 bit e il 4:2:2. Lo
  stesso vale per l'MPEG-2 4:2:2 se è installata l'estensione MPEG-2 di Microsoft. Nei file aperti da LibreCodecs,
  come `.mxf`, funzionano entrambi.
- Windows apre da sé i file `.mkv` e nasconde i flussi di cui non conosce il nome, come FFV1 e WavPack.
- I colori di Dolby Vision profilo 5 sono sbagliati, perché i suoi metadati non vengono usati.
- I contenuti protetti, come i Blu-ray e lo streaming, non si possono decodificare.
- LibreCodecs legge e basta: non salva e non converte.

## Guide tecniche

[Architettura](docs/README.md), [lettura e uscita video](src/README.md), [strumenti e distribuzione](tools/README.md) e
[test](tests/README.md), con i [campioni](tests/media/README.md) che usano.

## Licenza

[MIT](LICENSE). Contiene FFmpeg (LGPL 2.1 o successiva) e altro software elencato in
[THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt). In alcuni Paesi certi formati, soprattutto HEVC e VVC, sono
coperti da brevetti. LibreCodecs non comprende licenze su questi brevetti, né con il codice sorgente né con i programmi
già compilati: chi li ridistribuisce o li usa in un prodotto deve verificare se gli serve una licenza.

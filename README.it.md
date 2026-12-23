<p align="center"><img src="docs/logo.svg" width="112" alt=""></p>
<h1 align="center">LibreCodecs</h1>
<p align="center">I formati multimediali che Windows non conosce, nei programmi che usi già.</p>
<p align="center"><a href="README.md">English</a></p>

LibreCodecs insegna a Windows 10 e 11 ad aprire HEVC e HEIC, AV1, MPEG-2, ProRes, DTS e molti altri formati. Non
è un lettore: aggiunge i decoder nei punti in cui i programmi per Windows li cercano. Così il lettore
multimediale di Windows 11, Foto, Esplora file e gli altri programmi che si affidano a Windows funzionano e basta.

L'elenco dei formati, i dettagli e le prestazioni misurate sono nel [README in inglese](README.md).

## Installazione

Non esiste ancora un pacchetto pronto da scaricare, quindi va prima compilato. Servono Git e
[Visual Studio](https://visualstudio.microsoft.com) 2022 o successivo con *Sviluppo di applicazioni desktop con
C++*. In PowerShell, in una cartella senza spazi nel percorso:

```powershell
git clone https://github.com/tiadiff/librecodecs
cd librecodecs
.\build.ps1
.\dist\lcctl.exe install --all-users
```

Senza `--all-users` non serve un amministratore, ma nei programmi avviati come amministratore non funziona nulla.

Poi riavvia i programmi che devono usare i nuovi formati. Per rimuovere LibreCodecs usa *Impostazioni > App*
oppure `lcctl uninstall`: non lascia tracce.

## Buono a sapersi

**Le app dello Store**, compreso il lettore multimediale di Windows 11, accettano solo decoder contenuti in un
pacchetto. Quello di LibreCodecs non è firmato, perciò Windows lo installa solo con la *modalità sviluppatore*
attiva. Senza, tutto il resto funziona comunque.

**Le foto HEIC e AVIF** vengono aperte dalle *Estensioni per immagini HEIF* di Microsoft, se sono installate, con i
decoder di LibreCodecs al posto di quelli a pagamento dello Store. Quelle estensioni ignorano la trasparenza: se ti
serve, disinstallale da *Impostazioni > App* e le immagini le aprirà LibreCodecs da solo.

**Gli altri utenti del computer** possono usare i decoder dopo un'installazione con `--all-users`. Per le app dello
Store e le immagini ognuno deve eseguire una volta `lcctl install`: Windows le gestisce separatamente per ogni utente.

## Cosa non funziona

- Le app dello Store accettano decoder altrui, ma non chi apre i file al posto di Windows. Perciò `.flv`, `.mxf`, `.ogv`,
  `.rm` e gli altri file che Windows non sa aprire funzionano solo nei programmi desktop, non nel lettore multimediale
  di Windows 11.
- L'H.264 resta al decoder di Windows, che rifiuta i 10 bit e il 4:2:2.
- Windows apre da sé i file `.mkv` e nasconde i flussi di cui non conosce il nome, come FFV1.
- I colori di Dolby Vision profilo 5 sono sbagliati, perché i suoi metadati non vengono usati.
- I contenuti protetti, come i Blu-ray e lo streaming, non si possono decodificare.
- LibreCodecs legge e basta: non salva e non converte.

## Licenza

[MIT](LICENSE). Contiene FFmpeg (LGPL 2.1 o successiva) e altro software elencato in
[THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt). In alcuni Paesi certi formati, soprattutto HEVC e VVC, sono
coperti da brevetti: questo repository contiene solo codice sorgente. Chi distribuisce programmi compilati deve
verificare se gli serve una licenza.

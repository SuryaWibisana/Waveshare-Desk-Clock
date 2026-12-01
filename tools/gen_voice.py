#!/usr/bin/env python3
"""Make the clock's voice clips with Piper TTS.

  gen_voice.py MODEL.onnx voice.pcm [--header voice_clips.h]   built-in voice (raw PCM + C table)
  gen_voice.py MODEL.onnx en_US-kristin.pcm --pack              voice pack for the microSD card (voices/)
  gen_voice.py MODEL.onnx cs_CZ-jirka.pcm --pack --lang cs       Czech pack (also: --lang id = Indonesian)
  gen_voice.py --enums main/voice_langs.h                       clip numbers of the other languages (no Piper)

Needs `piper` (pip install piper-tts==1.2.0) and ffmpeg. Clips are 16 kHz mono s16le.
The clip list must stay in this order: the firmware refers to clips by number.
"""
import subprocess, os, struct, sys, tempfile

LANG = sys.argv[sys.argv.index("--lang") + 1] if "--lang" in sys.argv else "en"
ENUMS = sys.argv[sys.argv.index("--enums") + 1] if "--enums" in sys.argv else None
args = [a for i, a in enumerate(sys.argv[1:], 1) if not a.startswith("--") and sys.argv[i - 1] not in ("--lang", "--header", "--enums")]
if len(args) < 2 and not ENUMS: sys.exit(__doc__)
M, OUT = (args + ["", ""])[:2]
PACK = "--pack" in sys.argv
HEADER = sys.argv[sys.argv.index("--header") + 1] if "--header" in sys.argv else None
PIPER = os.environ.get("PIPER", "piper")
D = tempfile.mkdtemp()

ones="zero one two three four five six seven eight nine ten eleven twelve thirteen fourteen fifteen sixteen seventeen eighteen nineteen twenty".split()
nums={i:ones[i] for i in range(21)}
for i in (21,22,23): nums[i]="twenty-"+ones[i-20]
for i,w in ((25,"twenty-five"),(30,"thirty"),(35,"thirty-five"),(40,"forty"),(45,"forty-five"),(50,"fifty"),(55,"fifty-five")): nums[i]=w
clips=[("IT_IS","It's"),("OCLOCK","o'clock"),("HUNDRED","hundred"),("AM","A M"),("PM","P M"),("OH","oh")]
clips+= [("N%d"%k, w) for k,w in sorted(nums.items())]
# spoken weather (appended: earlier clip numbers stay the same)
clips+= [("W_DEGREES","degrees"),("W_MINUS","minus"),("W_CLEAR","clear sky"),("W_PARTLY","partly cloudy"),
         ("W_CLOUDY","cloudy"),("W_FOG","foggy"),("W_DRIZZLE","drizzle"),("W_RAIN","rain"),
         ("W_HEAVY_RAIN","heavy rain"),("W_SNOW","snow"),("W_SHOWERS","showers"),
         ("W_STORM","thunderstorms"),("W_FREEZING","freezing rain"),("W_RAIN_SOON","rain expected soon")]
# morning briefing (v1.9) - always append new words at the end, the firmware counts on the order
clips+=[("GOOD_MORNING","Good morning"),("GOOD_AFTERNOON","Good afternoon"),("GOOD_EVENING","Good evening"),
        ("HIGH_TODAY","Today's high is"),("EVENT_IN","Your next event is in"),("DAYS","days"),
        ("EVENT_TOMORROW","Your next event is tomorrow"),("EVENT_TODAY","You have an event today"),
        ("NICE_DAY","Have a nice day")]
# ---- other languages: own word lists (and own sentence rules in main/speech_lang.c) ----
# Always append new words at the end of a list: the firmware refers to them by number.
CS = [("N%d" % i, w) for i, w in enumerate("nula jedna dvě tři čtyři pět šest sedm osm devět deset jedenáct dvanáct třináct čtrnáct patnáct šestnáct sedmnáct osmnáct devatenáct".split())]
CS += [("N20","dvacet"),("N30","třicet"),("N40","čtyřicet"),("N50","padesát"),("N1M","jeden"),("N2M","dva"),
       ("IS","Je"),("ARE","Jsou"),("HOUR1","hodina"),("HOUR24","hodiny"),("HOUR5","hodin"),
       ("MIN1","minuta"),("MIN24","minuty"),("MIN5","minut"),
       ("DEG1","stupeň"),("DEG24","stupně"),("DEG5","stupňů"),("MINUS","minus"),
       ("CLEAR","jasno"),("PARTLY","polojasno"),("CLOUDY","zataženo"),("FOG","mlha"),("DRIZZLE","mrholení"),
       ("RAIN","déšť"),("HEAVY_RAIN","silný déšť"),("SNOW","sněžení"),("SHOWERS","přeháňky"),("STORM","bouřky"),
       ("FREEZING","mrznoucí déšť"),("RAIN_SOON","brzy začne pršet"),
       ("GOOD_MORNING","Dobré ráno"),("GOOD_AFTERNOON","Dobré odpoledne"),("GOOD_EVENING","Dobrý večer"),
       ("HIGH_TODAY","Nejvyšší teplota dnes"),("EVENT_IN","Další událost je za"),("DAY1","den"),("DAYS24","dny"),("DAYS5","dní"),
       ("EVENT_TOMORROW","Další událost je zítra"),("EVENT_TODAY","Dnes máte událost"),("NICE_DAY","Hezký den")]
ID = [("N%d" % i, w) for i, w in enumerate("nol satu dua tiga empat lima enam tujuh delapan sembilan sepuluh sebelas".split())]
ID += [("BELAS","belas"),("PULUH","puluh"),("NOW","Sekarang pukul"),("PAST","lewat"),("MINUTES","menit"),("EXACT","tepat"),
       ("TEMP","Suhu"),("DEG","derajat"),("MINUS","minus"),
       ("CLEAR","cerah"),("PARTLY","cerah berawan"),("CLOUDY","berawan"),("FOG","berkabut"),("DRIZZLE","gerimis"),
       ("RAIN","hujan"),("HEAVY_RAIN","hujan lebat"),("SNOW","salju"),("SHOWERS","hujan lokal"),("STORM","badai petir"),
       ("FREEZING","hujan beku"),("RAIN_SOON","sebentar lagi akan hujan"),
       ("GOOD_MORNING","Selamat pagi"),("GOOD_AFTERNOON","Selamat siang"),("GOOD_EVENING","Selamat malam"),("GOOD_LATE_AFTERNOON","Selamat sore"),
       ("HIGH_TODAY","Suhu tertinggi hari ini"),("EVENT_IN","Acara berikutnya dalam"),("DAYS","hari"),
       ("EVENT_TOMORROW","Besok ada acara"),("EVENT_TODAY","Hari ini ada acara"),("NICE_DAY","Semoga hari Anda menyenangkan")]
LISTS = {"cs": CS, "id": ID}

if ENUMS:
    with open(ENUMS, "w") as f:
        f.write("#pragma once\n/* Generated by tools/gen_voice.py --enums: clip numbers of the voice packs in other languages */\n\n")
        for lang, lst in LISTS.items():
            L = lang.upper()
            f.write("typedef enum {\n" + "".join(f"    {L}_{n},\n" for n, _ in lst) + f"    {L}_COUNT\n}} {lang}_clip_t;\n\n")
    print(ENUMS); sys.exit(0)
if LANG != "en": clips = LISTS[LANG]

blob=b""; idx=[]
for name,text in clips:
    wav=f"{D}/{name}.wav"; raw=f"{D}/{name}.raw"
    subprocess.run([PIPER,"--model",M,"--output_file",wav],input=(text+".").encode(),check=True,capture_output=True)
    # trim leading/trailing silence, normalise, 16k mono s16le
    subprocess.run(["ffmpeg","-y","-loglevel","error","-i",wav,"-af",
      "silenceremove=start_periods=1:start_threshold=-45dB:start_silence=0.02,areverse,silenceremove=start_periods=1:start_threshold=-45dB:start_silence=0.04,areverse,loudnorm=I=-16:TP=-1.5",
      "-ar","16000","-ac","1","-f","s16le",raw],check=True)
    data=open(raw,"rb").read()
    if len(data)%2: data+=b"\0"
    idx.append((name,len(blob),len(data))); blob+=data

if PACK:   # "DCV2", count, language (4 bytes), (offset, length) * count, PCM
    with open(OUT,"wb") as f:
        f.write(b"DCV2"+struct.pack("<I",len(idx))+LANG.encode().ljust(4,b"\0"))
        for _,o,l in idx: f.write(struct.pack("<II",o,l))
        f.write(blob)
else:
    open(OUT,"wb").write(blob)
if HEADER:
    with open(HEADER,"w") as f:
        f.write("#pragma once\n/* Generated by tools/gen_voice.py: Piper TTS, 16 kHz mono s16le */\n#include <stdint.h>\n\n")
        if any(n == "GOOD_MORNING" for n,_,_ in idx): f.write("#define VOICE_HAS_BRIEFING 1\n\n")
        f.write("typedef enum {\n"+"".join(f"    CLIP_{n},\n" for n,_,_ in idx)+"    CLIP_COUNT\n} voice_clip_t;\n\n")
        f.write("static const struct { uint32_t off, len; } voice_clip_tab[CLIP_COUNT] = {\n"+"".join(f"    {{ {o:7d}, {l:6d} }},  /* {n} */\n" for n,o,l in idx)+"};\n")
print(OUT, len(idx),"clips", len(blob)//1024,"KB")

# Translation

Hold the sentence key with the trigger, or select text, and Lexiglance shows the sentence in English. The
**Translation** page chooses what translates.

| Translate with                    | Needs                                     | Where the text goes                 |
|-----------------------------------|-------------------------------------------|-------------------------------------|
| The models below                  | 120 to 370 MB for each language           | Stays on this computer              |
| A language model on this computer | A model file, and the memory to hold it   | Stays on this computer              |
| A server                          | Ollama, LM Studio, llama.cpp or a service | To the address in **Address**, only |

A small model answers in a fraction of a second, but it gets slang, dialect and half sentences wrong. A language model
understands more and takes longer. When a language model or a server cannot answer,
the small model of that language translates instead, if it is downloaded. **Overview -> Check health** gives the reason.

## A language model on this computer

1. Open **Translation -> What translates** and choose **A language model on this computer**.
2. Click **Download**. This gets the model and [llama.cpp](https://github.com/ggml-org/llama.cpp), which runs it. Both
   are checked against a known checksum.
3. Type a sentence under **Try it**.

On Linux, llama.cpp needs the library `libgomp`, which most desktops have. On Windows, a model does not run while
Lexiglance [runs as administrator](autostart.md#run-as-administrator-windows): the small models translate then. A server
works in both cases.

| Model       | Languages                                           | Download | Memory | Time for one line |
|-------------|-----------------------------------------------------|----------|--------|-------------------|
| Rikai 0.8B  | Japanese                                            | 530 MB   | 0.9 GB | 0.2 s             |
| Hy-MT3 1.8B | Japanese, Korean, Russian, Ukrainian, Greek, German | 1.3 GB   | 1.9 GB | 0.5 s             |

The times are from a Ryzen 9 5950X with four threads. In a blind test on 211 new Japanese lines (dialect, slang, chat,
subtitles, games, text with OCR mistakes), this many translations were wrong or invented:

| Model                              | Wrong | Right meaning |
|------------------------------------|-------|---------------|
| Rikai 0.8B                         | 9 %   | 83 %          |
| Hy-MT3 1.8B                        | 8 %   | 83 %          |
| FuguMT, the small model            | 22 %  | 63 %          |
| OPUS-MT, the small model up to 1.5 | 29 %  | 53 %          |

On 25 or more lines for each language, Hy-MT3 is clearly better than the small models of Korean, Russian and Greek. It
is about equal in Ukrainian and German. The small model of Polish made fewer mistakes than Hy-MT3 did, so Polish stays
with it. No model is good at internet slang.

**Another GGUF file…** in the list takes any chat or translation model in the GGUF format, such as those on
[Hugging Face](https://huggingface.co/models?library=gguf&pipeline_tag=translation). A model file can attack the program
that reads it, so use files from a trusted source only. llama.cpp runs as a process of its own, answers only to
Lexiglance and to nothing on the network, and is ended about ten minutes after the last translation.

There is no llama.cpp download for Intel Macs, and on Windows llama.cpp does not run while **Run as administrator** is
on. A server works there.

## A server

**Address** takes a server that speaks OpenAI's chat completions:

| Server                           | Address                  |
|----------------------------------|--------------------------|
| [Ollama](https://ollama.com)     | `http://localhost:11434` |
| [LM Studio](https://lmstudio.ai) | `http://localhost:1234`  |
| llama.cpp (`llama-server`)       | `http://localhost:8080`  |
| An online service                | As the service gives it  |

**List models** asks the server which models it has. **Key** is for a server that wants one. It is kept in `config.json`
on this computer and is left out of problem reports.

- Every text that is translated goes to the address, with the instructions and the key. For a server on another machine
  or on the internet, that includes whatever the sentence key is pressed on.
- An address on the internet must start with `https://`. `http://` works for this computer and the local network.
- A model that thinks before it answers is asked not to. One that does so anyway is slow.

## Instructions

**Instructions** replaces what the model is told. `{language}` stands for the language's name.

- Without `{text}`, the instructions come first and the text follows as its own message.
- With `{text}`, the whole message is what is written there.

```text
Translate this {language} game dialogue into casual English. Keep names in Japanese order. {text}
```

An empty field uses the instructions the model was trained with, or general ones for a model Lexiglance does not know.

## Settings file

```json
"translation": {
  "engine": "server",
  "file": "",
  "server": {
    "url": "http://localhost:11434",
    "model": "gemma3:4b",
    "key": ""
  },
  "prompt": ""
}
```

`engine` is `models`, `file` or `server`. `file` is the full path of a GGUF file, or the name of a model that Lexiglance
downloaded.

## The small models

Each language names its model in its JSON file, so a different one can be used without a rebuild. See
[languages.md](languages.md).

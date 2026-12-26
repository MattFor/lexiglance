# OCR models

PaddleOCR reads the screen in two steps. One detection model finds the lines. A recognition model for each script reads
them. **Scanning -> Download PaddleOCR** gets the models of the languages in use:

| Reads                                          | Model                                                                                                            | Size    | Licence    |
|------------------------------------------------|------------------------------------------------------------------------------------------------------------------|---------|------------|
| Lines (detection)                              | [PP-OCRv6 small](https://www.modelscope.cn/models/RapidAI/RapidOCR)                                              | 9.9 MB  | Apache 2.0 |
| Japanese                                       | [PP-OCRv6 manga](https://huggingface.co/Kellenok/PP-OCRv6_manga), PP-OCRv6 small trained further with Manga109-s | 21.3 MB | Apache 2.0 |
| Russian, Ukrainian                             | [PP-OCRv6 small Cyrillic](https://huggingface.co/metrika-labs/PP-OCRv6_small_rec_cyrillic_onnx)                  | 12.5 MB | Apache 2.0 |
| Korean                                         | [PP-OCRv5 mobile Korean](https://www.modelscope.cn/models/RapidAI/RapidOCR)                                      | 13.5 MB | Apache 2.0 |
| Greek                                          | [PP-OCRv5 mobile Greek](https://www.modelscope.cn/models/RapidAI/RapidOCR)                                       | 7.8 MB  | Apache 2.0 |
| German, Polish, and add-ons that name no model | [PP-OCRv6 small](https://www.modelscope.cn/models/RapidAI/RapidOCR)                                              | 21.2 MB | Apache 2.0 |

The model of an older version of Lexiglance reads until the better one is downloaded. **Scanning** then shows
**Download better PaddleOCR models**.

## Own models

**Scanning -> Own recognition model -> Choose...** takes a PaddleOCR text recognition model in ONNX format. Lexiglance
copies it, so the chosen file can be moved or deleted. **Remove** deletes the copy, and the downloaded model reads
again.

- PaddleOCR must be downloaded first: the runtime and the detection model come with it.
- The model gets pictures 48 pixels high, in BGR order, with values from -1 to 1.
- It needs a list of its characters: in the model (the metadata `character`, as in RapidOCR's models), or in a `.txt`
  with the same name beside it, one character to a line. PaddleOCR's own dictionary files have this form.
- It reads the languages whose letters are all in the list. A model that knows Japanese reads only Japanese. The other
  languages keep their downloaded models.

The copy is in the data folder, in `ocr/custom`, as `rec.onnx` and `rec.txt`. A detection model has no button: put it
there as `det.onnx`, then restart Lexiglance. It takes a picture whose sides are multiples of 32 and gives one map of
the same size.

Lexiglance tries each own model when it loads it. If one does not work, **Scanning** says why, and the downloaded model
reads in its place.

## Measure a model

`tools/ocr-bench` draws chats, subtitles, novels, web pages and game text, and counts the letters that are misread. It
reads with the models in `build/ocr-bench/home/data/ocr`, an own model in `custom` there included:

```bash
SCREENS=1 bash tools/ocr-bench/run.sh build/release before
SCREENS=1 bash tools/ocr-bench/run.sh build/release after before    # beside the results before it
```

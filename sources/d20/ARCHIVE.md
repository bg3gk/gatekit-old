# D20 Loading Indicator

Сохранены все 29 файлов ветки dev в версии 6e2f240. [Описание мода](README.md) и [разбор материалов и рендера](docs/prism-model.md) относятся к исходной структуре проекта. Для чтения расчёта лучей начните с [prism.cs](tools/prism.cs), для движения пластин, цвета и упаковки — с [build.cs](build.cs). В [исследовании D20](../../research/core/mods.md) разобраны ограничения Noesis.

Ресурсы извлечены из локальной копии игры и размещены по путям, которые использует мод. Они не входили в исходный Git мода.

- [Модель астральной призмы](dist/prism/QUEST_Mysterious_Puzzlebox_A.glb)
- Текстуры материала — [albedo](dist/prism/albedo.dds), [normal](dist/prism/normal.dds), [physical](dist/prism/physical.dds)
- Эффекты — [pulse](dist/prism/pulse.dds), [flare](dist/prism/flare.dds), [spark](dist/prism/spark.dds), [star](dist/prism/star.dds)
- Шрифты — [Quadraat](dist/fonts/QuadraatOffcPro.ttf) и [Quadraat Bold](dist/fonts/QuadraatOffcPro-Bold.ttf)

В исходной ветке сборка ссылается на соседний GateKit. Для продолжения разработки подготовлен отдельный локальный проект в ветке standalone. В нём есть зависимости, подготовленные кадры и готовые пакеты. Отдельный проект нужен для работы, архивный снимок сохраняет исходное состояние.

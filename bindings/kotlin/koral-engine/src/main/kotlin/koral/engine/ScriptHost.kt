package koral.engine

import java.lang.foreign.Arena
import java.lang.foreign.MemorySegment
import java.lang.foreign.ValueLayout.ADDRESS
import java.lang.foreign.ValueLayout.JAVA_BOOLEAN
import java.lang.foreign.ValueLayout.JAVA_INT
import java.lang.foreign.ValueLayout.JAVA_LONG
import java.lang.invoke.MethodHandles
import java.net.URLClassLoader
import java.nio.file.Files
import java.nio.file.Path
import java.util.concurrent.TimeUnit
import koral.Log
import koral.interop.Native as Koral

/**
 * A project's scripts, running in a scene: every [Script] class among the compiled classes of a folder, registered
 * with the engine as a component, and all of them loaded again when they change.
 *
 * Given the [sources] and a [compiler] — Kotlin's own, in this process, as the engine's programs have it — [poll]
 * compiles them on a thread of its own when a source is saved, each build into a folder of its own under [classes],
 * and loads it once it is done. Given a [compile] command instead, it runs that and loads what it wrote into
 * [classes]. Given neither, it watches [classes] for an IDE or a continuous build to write into.
 *
 * The data is the engine's, so it stays across a reload: each entity keeps the properties whose name and type are
 * the same, a new property starts at zero, and a script that was started is not started again. Scripts that do not
 * compile change nothing: the ones running carry on, and the compiler's errors are logged.
 */
class ScriptHost(
    private val world: World,
    val classes: Path,
    val sources: Path? = null,
    val compile: List<String>? = null,
    private val parent: ClassLoader = ScriptHost::class.java.classLoader,
    /**
     * What compiles [sources] in this process instead, on a thread of its own, so that frames carry on as it does: each
     * build into a folder of its own under [classes], loaded once it is done. A build of the sources as they are is
     * not made again: the one from before is loaded at once.
     */
    val compiler: ScriptCompiler? = null,
) : AutoCloseable {
    private var loader: URLClassLoader? = null
    /** Where the classes being run are: [classes], or with a [compiler], its last build that succeeded. */
    private var current: Path = classes
    private var compiling: java.util.concurrent.Future<Built>? = null
    private var compileAgain = false
    private var closed = false

    /** A build of the [compiler]'s: where it went, of the sources as they were, and what was wrong when it failed. */
    private class Built(val into: Path, val sources: String, val errors: List<String>?)
    private val registered = LinkedHashMap<String, Registered>()
    private val resources = LinkedHashMap<String, RegisteredResource>()
    private val passes = LinkedHashMap<String, RegisteredPass>()
    private val conditions = LinkedHashMap<String, RegisteredCondition>()
    private val functions = LinkedHashMap<String, RegisteredFunction>()

    /** The functions the scripts declare for the graph, by the name a ScriptFunction node gives them: `<Class>.<function>`. */
    val functionNames: Set<String> get() = functions.keys

    /** The conditions the scripts declare, by the name a node's `conditions` gives them: `<Class>.<function>`. */
    val conditionNames: Set<String> get() = conditions.keys
    private var snapshot = ""
    private var pending = ""
    private var pendingSince = 0L
    private var lastPoll = 0L

    /** The scripts there are now, by name. */
    val scripts: Set<String> get() = registered.keys
    /** The scripts that make resources there are now, by name: what the graph's Script nodes can name. */
    val resourceScripts: Set<String> get() = resources.keys
    /** How many times the scripts have been loaded. */
    var generation = 0
        private set
    /** What went wrong with the last load that failed; empty once one succeeds. */
    var errors: List<String> = emptyList()
        private set
    /** How long the files must have stopped changing before they are loaded again, in milliseconds. */
    var settleTime = 300L
    /** How often [poll] looks at the files, in milliseconds. */
    var pollInterval = 250L

    /** Builds (when there is a command to) and registers the scripts. False, with [errors], when that fails. */
    fun load(): Boolean {
        snapshot = snapshot()
        if (compiler != null) {
            // Built already, of the sources as they are: loaded now. Otherwise built, and loaded once it is.
            val stamp = classes.resolve("built")
            val kept = runCatching { Files.readString(stamp) }.getOrNull()?.split('\n', limit = 2)
            if (kept != null && kept.size == 2 && kept[1] == snapshot && Files.isDirectory(classes.resolve(kept[0]))) {
                current = classes.resolve(kept[0])
                return reload()
            }
            startCompile()
            return true
        }
        return reload()
    }

    /** Whether the [compiler] is building the scripts now. */
    val isCompiling: Boolean get() = compiling != null

    /** Waits for the build the [compiler] is making, and loads it: what a test, or a program on its last frame, does. */
    fun awaitCompile(): Boolean {
        val running = compiling ?: return false
        compiling = null
        return applyBuild(running.get())
    }

    private fun startCompile() {
        val compiler = compiler ?: return
        if (compiling != null) { compileAgain = true; return }
        val sources = snapshot()
        val into = classes.resolve("b" + java.lang.Long.toString(System.currentTimeMillis(), 36))
        Log.info("[scripts] compiling...")
        compiling = compileThread.submit<Built> {
            val errors = try {
                Files.createDirectories(into)
                compiler.compile(into)
            } catch (e: Throwable) {
                listOf("the compiler failed: $e")
            }
            Built(into, sources, errors)
        }
    }

    private fun applyBuild(built: Built): Boolean {
        if (closed) return false
        val ok = if (built.errors != null) {
            errors = built.errors
            Log.error("[scripts] they did not compile; what was running carries on.\n" + built.errors.joinToString("\n"))
            deleteBuild(built.into)
            false
        } else {
            val before = current
            current = built.into
            if (reload()) {
                runCatching { Files.writeString(classes.resolve("built"), built.into.fileName.toString() + "\n" + built.sources) }
                // What earlier builds left: gone, now that nothing loads from them.
                runCatching {
                    Files.list(classes).use { all -> all.filter { Files.isDirectory(it) && it != current }.toList() }.forEach { deleteBuild(it) }
                }
                true
            } else {
                current = before
                deleteBuild(built.into)
                false
            }
        }
        if (compileAgain) { compileAgain = false; startCompile() }
        return ok
    }

    private fun deleteBuild(folder: Path) {
        runCatching {
            Files.walk(folder).use { files -> files.sorted(Comparator.reverseOrder()).toList() }.forEach { Files.deleteIfExists(it) }
        }
    }

    /** Between frames: loads the scripts again when the files changed and have settled. True when it did. */
    fun poll(): Boolean {
        compiling?.let { running ->
            if (!running.isDone) return@let
            compiling = null
            return applyBuild(running.get())
        }
        val now = System.nanoTime() / 1_000_000
        if (now - lastPoll < pollInterval) return false
        lastPoll = now
        val seen = snapshot()
        if (seen == snapshot) { pending = ""; return false }
        if (seen != pending) { pending = seen; pendingSince = now; return false }
        if (now - pendingSince < settleTime) return false
        snapshot = seen
        pending = ""
        if (compiler != null) { startCompile(); return false }
        return reload().also { if (compile != null) snapshot = snapshot() }
    }

    /** Loads the scripts as they are now. False, changing nothing, when they do not build. */
    fun reload(): Boolean {
        if (compile != null) {
            val failed = build(compile)
            if (failed != null) {
                errors = failed
                Log.error("[scripts] they did not compile; what was running carries on.\n" + failed.joinToString("\n"))
                return false
            }
        }
        val next = ScriptLoader(current, parent)
        val types = try {
            classNames().mapNotNull { name ->
                val type = next.loadClass(name)
                if (((Setup::class.java.isAssignableFrom(type) || ResourceScript::class.java.isAssignableFrom(type) || PassScript::class.java.isAssignableFrom(type))
                     && !java.lang.reflect.Modifier.isAbstract(type.modifiers)
                    && type.constructors.any { it.parameterCount == 0 }) || (Conditions::class.java.isAssignableFrom(type) && type != Conditions::class.java)
                    || (GraphFunctions::class.java.isAssignableFrom(type) && type != GraphFunctions::class.java)) type else null
            }.sortedBy { it.name }
        } catch (e: LinkageError) {
            return refuse(next, "the classes could not be loaded: $e")
        } catch (e: ClassNotFoundException) {
            return refuse(next, "the classes could not be loaded: $e")
        }
        // The layouts first: a property a script cannot keep changes nothing.
        val conditionTypes = types.filter { Conditions::class.java.isAssignableFrom(it) }
        val functionTypes = types.filter { GraphFunctions::class.java.isAssignableFrom(it) }
        val layouts = try {
            (types - conditionTypes.toSet() - functionTypes.toSet()).map { it to ScriptLayout.of(it) }
        } catch (e: EngineException) {
            return refuse(next, e.message ?: "a script has a property it cannot keep")
        }

        // The code that is going stops being called before it goes. Its data stays where it is.
        val gone = (registered.keys + resources.keys + passes.keys) - layouts.map { it.second.name }.toSet()
        registered.values.forEach { it.unregister() }
        registered.clear()
        resources.values.forEach { it.unregister() }
        resources.clear()
        passes.values.forEach { it.unregister() }
        passes.clear()
        conditions.values.forEach { it.unregister() }
        conditions.clear()
        functions.values.forEach { it.unregister() }
        functions.clear()

        val failed = mutableListOf<String>()
        // Each @Condition function of a Conditions class — its companion's, @JvmStatic, or an object's: one the graph's
        // ForEach and Filter nodes can name.
        for (type in conditionTypes)
            for (method in type.declaredMethods.sortedBy { it.name }) {
                val marked = method.getAnnotation(Condition::class.java) ?: continue
                val condition = RegisteredCondition(world, "${type.simpleName}.${method.name}", method, marked.components)
                val problem = condition.problem
                when {
                    problem != null -> failed += "${condition.name}: $problem"
                    condition.name in conditions -> failed += "${condition.name}: there is another of that name — a condition's function has no overloads"
                    condition.register() -> conditions[condition.name] = condition
                    else -> failed += "${condition.name}: ${Native.lastError}"
                }
            }
        // Each @GraphFunction function of a GraphFunctions class: one a ScriptFunction node can call.
        for (type in functionTypes)
            for (method in type.declaredMethods.sortedBy { it.name }) {
                if (method.getAnnotation(GraphFunction::class.java) == null) continue
                val function = RegisteredFunction(world, "${type.simpleName}.${method.name}", method)
                val problem = function.problem
                when {
                    problem != null -> failed += "${function.name}: $problem"
                    function.name in functions -> failed += "${function.name}: there is another of that name — a graph's function has no overloads"
                    function.register() -> functions[function.name] = function
                    else -> failed += "${function.name}: ${Native.lastError}"
                }
            }
        for ((type, layout) in layouts) {
            // One that says what a pass does is a ScriptPass node's to run, and no component.
            if (PassScript::class.java.isAssignableFrom(type)) {
                val pass = RegisteredPass(world, type, layout)
                val why = try {
                    pass.problem ?: if (pass.register()) null else Native.lastError
                } catch (e: java.lang.reflect.InvocationTargetException) {
                    "making one threw ${e.targetException.javaClass.simpleName}: ${e.targetException.message}"
                }
                if (why == null) passes[layout.name] = pass else failed += "${layout.name}: $why"
                continue
            }
            // One that makes resources is a Script node's to run, and no component.
            if (ResourceScript::class.java.isAssignableFrom(type)) {
                val resource = RegisteredResource(world, type, layout)
                val why = try {
                    if (resource.register()) null else Native.lastError
                } catch (e: java.lang.reflect.InvocationTargetException) {
                    "making one threw ${e.targetException.javaClass.simpleName}: ${e.targetException.message}"
                }
                if (why == null) resources[layout.name] = resource else failed += "${layout.name}: $why"
                continue
            }
            @Suppress("UNCHECKED_CAST")
            val script = Registered(world, type as Class<out Setup>, layout)
            if (script.register()) registered[layout.name] = script else failed += "${layout.name}: ${Native.lastError}"
        }
        loader?.let { ScriptLayout.forget(it); it.close() }
        loader = next
        ++generation
        errors = failed
        failed.forEach { Log.error("[scripts] $it") }
        Log.info("[scripts] loaded: " + (if (registered.isEmpty() && resources.isEmpty() && passes.isEmpty()) "none" else (registered.keys + resources.keys + passes.keys).sorted().joinToString(", "))
                 + (if (gone.isNotEmpty()) " (gone: ${gone.joinToString(", ")})" else ""))
        return true
    }

    private fun refuse(next: URLClassLoader, why: String): Boolean {
        ScriptLayout.forget(next)
        next.close()
        errors = listOf(why)
        Log.error("[scripts] $why")
        return false
    }

    override fun close() {
        closed = true
        registered.values.forEach { it.unregister() }
        registered.clear()
        resources.values.forEach { it.unregister() }
        resources.clear()
        passes.values.forEach { it.unregister() }
        passes.clear()
        conditions.values.forEach { it.unregister() }
        conditions.clear()
        functions.values.forEach { it.unregister() }
        functions.clear()
        loader?.let { ScriptLayout.forget(it); it.close() }
        loader = null
    }

    /** Runs the build. Null when it succeeded, and what it printed when it did not. */
    private fun build(command: List<String>): List<String>? {
        val process = try {
            ProcessBuilder(command).directory((sources ?: classes).toFile().let { if (it.isDirectory) it else it.parentFile }).redirectErrorStream(true).start()
        } catch (e: java.io.IOException) {
            return listOf("the build could not be run (${command.joinToString(" ")}): ${e.message}")
        }
        val output = process.inputStream.bufferedReader().readLines()
        if (!process.waitFor(10, TimeUnit.MINUTES)) { process.destroyForcibly(); return listOf("the build did not finish in ten minutes") }
        if (process.exitValue() == 0) return null
        // What matters of what it said: the lines that name an error, or all of it when none does.
        return output.filter { it.startsWith("e: ") || it.contains("error:") }.ifEmpty { output.takeLast(20) }.ifEmpty { listOf("the build failed") }
    }

    private fun classNames(): List<String> {
        if (!Files.isDirectory(current)) return emptyList()
        return Files.walk(current).use { files ->
            files.filter { it.toString().endsWith(".class") }
                .map { current.relativize(it).toString().removeSuffix(".class").replace(java.io.File.separatorChar, '.') }
                .filter { '$' !in it }      // a lambda's, an inner class's: none is a script by itself
                .sorted().toList()
        }
    }

    /**
     * What a build is of, as it is now: each file's path, when it was written and how big it is — of the scripts, and of
     * whatever else the [compiler] reads (the engine's package, the modules' scripts, the jars it compiles against). A
     * build kept from before is loaded only when this is what it was built of.
     */
    private fun snapshot(): String {
        val watched = sources?.takeIf { compile != null || compiler != null } ?: classes
        val all = (listOf(watched) + (compiler?.inputs ?: emptyList())).distinct()
        fun stamp(file: Path) = "$file|${Files.getLastModifiedTime(file).toMillis()}|${Files.size(file)}"
        return all.flatMap { path ->
            when {
                Files.isDirectory(path) -> Files.walk(path).use { files ->
                    files.filter { Files.isRegularFile(it) && (it.toString().endsWith(".kt") || it.toString().endsWith(".class")) }.sorted().map(::stamp).toList()
                }
                Files.isRegularFile(path) -> listOf(stamp(path))
                else -> emptyList()
            }
        }.joinToString("\n")
    }

    /**
     * The scripts' classes from [classes] first, and only the rest from [parent]. A project run by its build has that
     * same folder on its own classpath: asked first, the parent would hand every reload the classes it loaded once.
     */
    private class ScriptLoader(classes: Path, parent: ClassLoader) : URLClassLoader(arrayOf(classes.toUri().toURL()), parent) {
        override fun loadClass(name: String, resolve: Boolean): Class<*> = synchronized(getClassLoadingLock(name)) {
            val type = findLoadedClass(name) ?: try { findClass(name) } catch (_: ClassNotFoundException) { super.loadClass(name, false) }
            if (resolve) resolveClass(type)
            type
        }
    }

    // ---- one script type, registered ---------------------------------------------------------------------------

    /** A script class as the engine has it: the functions it calls, and the object each entity's calls are made on. */
    internal class Registered(private val world: World, private val type: Class<out Setup>, val layout: ScriptLayout) {
        private val instances = HashMap<Entity, Setup>()
        private val reported = HashSet<Hook>()
        private val key = nextKey++
        private var component = Native.NO_COMPONENT

        fun register(): Boolean = Arena.ofConfined().use { a ->
            live[key] = this
            val callbacks = a.allocate(Native.CALLBACKS)
            callbacks.setAtIndex(ADDRESS, 0, MemorySegment.ofAddress(key))
            // Only what the class does: a hook it leaves as Script has it is not called at all — for thousands of entities a
            // frame, a call each into a function that does nothing. Destroyed as well when anything is: it is when an entity's
            // object goes. A script that is only data — fields, and no hook — is called for nothing, and costs nothing a frame.
            val does = Hook.entries.filter { overrides(type, it) }
            Hook.entries.forEachIndexed { i, hook ->
                val called = hook in does || (hook == Hook.Destroyed && does.isNotEmpty())
                callbacks.setAtIndex(ADDRESS, 1L + i, if (called) stubs[i] else MemorySegment.NULL)
            }
            val fields = a.allocate(Native.FIELD, maxOf(layout.properties.size, 1).toLong())
            layout.properties.forEachIndexed { i, p ->
                val at = i * Native.FIELD.byteSize()
                fields.set(ADDRESS, at, a.allocateFrom(p.field.name))
                fields.set(ADDRESS, at + 8, a.allocateFrom(p.type))
                fields.set(JAVA_INT, at + 16, p.offset)
                fields.set(JAVA_INT, at + 20, p.size)
            }
            component = Native.kengine_script_register.invokeExact(world.document, a.allocateFrom(layout.name), layout.size.toLong(), layout.alignment.toLong(),
                                                                   fields, layout.properties.size.toLong(), callbacks) as Int
            if (component == Native.NO_COMPONENT) live.remove(key)
            component != Native.NO_COMPONENT
        }

        fun unregister() {
            Arena.ofConfined().use { a ->
                // A statement, not the lambda's value: a handle that returns nothing must be called as one that does.
                Native.kengine_script_unregister.invokeExact(world.document, a.allocateFrom(layout.name))
                Unit
            }
            live.remove(key)
            instances.clear()
        }

        private val generated = HashMap<Entity, Long>()     // each entity's fields when its mesh was made of them

        /**
         * Makes [entity]'s mesh of the generator's fields as they are, when they are not what it was made of: named for
         * the script and the fields, so that every entity of the same fields has the same one, made once.
         */
        private fun generate(script: Setup, entity: Entity, data: MemorySegment) {
            val bytes = data.reinterpret(maxOf(layout.size, 1).toLong())
            var hash = -3750763034362895579L
            for (i in 0 until layout.size) hash = (hash xor (bytes.get(java.lang.foreign.ValueLayout.JAVA_BYTE, i.toLong()).toLong() and 0xff)) * 1099511628211L
            if (generated[entity] == hash) return
            generated[entity] = hash
            val name = "gen/${layout.name}/${java.lang.Long.toHexString(hash).padStart(16, '0')}"
            if (script is MeshGenerator) {
                val made = world.generated.getOrPut(name) {
                    val mesh = MeshWriter()
                    script.initialize(mesh)
                    if (mesh.vertexCount == 0) throw EngineException("${layout.name} wrote no positions: a mesh is made of where its vertices are")
                    world.meshes.create(name, mesh.vertexCount, mesh.attributes, mesh.indexList, mesh.bufferLayout)
                }
                world.meshes.give(entity, made)
            }
            if (script is ImageGenerator) {
                val picture = "$name/picture"
                val made = world.generated.getOrPut(picture) {
                    val image = ImageWriter()
                    script.initialize(image)
                    java.lang.foreign.Arena.ofConfined().use { a ->
                        val texels = a.allocateFrom(java.lang.foreign.ValueLayout.JAVA_BYTE, *image.texels)
                        val created = Native.kengine_image_create.invokeExact(world.document, a.allocateFrom(picture), image.width, image.height, texels) as MemorySegment
                        if (created == MemorySegment.NULL) throw EngineException(Native.lastError)
                        Native.text(created)
                    }
                }
                val given = java.lang.foreign.Arena.ofConfined().use { a ->
                    Native.kengine_entity_give_picture.invokeExact(world.document, Native.entity(a, entity), a.allocateFrom(script.into), a.allocateFrom(made)) as Boolean
                }
                if (!given) throw EngineException("${layout.name} makes its entity's ${script.into}, and no material of it has a picture so named")
            }
        }

        /** The bytes of what it starts over for, and each entity's as the script last left them. */
        private val restarting = layout.properties.filter { it.reinitializes }
        private val seen = HashMap<Entity, ByteArray>()

        private fun watched(data: MemorySegment): ByteArray {
            val bytes = data.reinterpret(maxOf(layout.size, 1).toLong())
            val out = ByteArray(restarting.sumOf { it.size })
            var at = 0
            for (p in restarting) {
                MemorySegment.copy(bytes, java.lang.foreign.ValueLayout.JAVA_BYTE, p.offset.toLong(), out, at, p.size)
                at += p.size
            }
            return out
        }

        private fun dataOf(entity: Entity): MemorySegment? = Scratch.use { a ->
            val now = Native.kecs_get.invokeExact(world.handle, Native.entity(a, entity), component) as MemorySegment
            if (now == MemorySegment.NULL) null else now
        }

        /** Something else changed what it starts over for: it goes, and is added again. */
        private fun startOverIfChanged(entity: Entity, data: MemorySegment) {
            val last = seen[entity] ?: return
            if (last.contentEquals(watched(data))) return
            for (hook in listOf(Hook.Disabled, Hook.Destroyed, Hook.Created, Hook.Enabled, Hook.Started)) call(hook, entity, dataOf(entity) ?: return, 0f)
        }

        fun call(hook: Hook, entity: Entity, given: MemorySegment, time: Float) {
            var data = given
            if (restarting.isNotEmpty() && (hook == Hook.Update || hook == Hook.FixedUpdate)) {
                startOverIfChanged(entity, data)
                data = dataOf(entity) ?: return
            }
            val script = instances.getOrPut(entity) {
                type.getDeclaredConstructor().newInstance().also { it.entity = entity; it.world = world }
            }
            layout.load(script, data.reinterpret(maxOf(layout.size, 1).toLong()))
            try {
                when (hook) {
                    Hook.Created -> script.createdCore()
                    Hook.Enabled -> script.onEnabled()
                    Hook.Started -> script.initializeCore()
                    Hook.FixedUpdate -> (script as? FixedStep)?.fixedUpdate(time)
                    Hook.Update -> (script as? PerFrame)?.update(time)
                    Hook.LateUpdate -> (script as? PerFrame)?.lateUpdate(time)
                    Hook.Prepare -> {
                        (script as? BeforeDraw)?.prepare()
                        if (script is MeshGenerator || script is ImageGenerator) generate(script, entity, data)
                    }
                    Hook.Disabled -> script.onDisabled()
                    Hook.Destroyed -> script.onDestroyed()
                }
            } catch (e: Throwable) {
                // Said once for each kind of call: a script that throws every frame would bury everything else.
                if (reported.add(hook)) Log.error("[scripts] ${layout.name}.$hook threw on $entity: ${e.stackTraceToString()}")
            }
            // What it did may have moved its data, or taken it away: found again before anything is put back.
            if (hook == Hook.Destroyed) { instances.remove(entity); generated.remove(entity); seen.remove(entity); return }
            Scratch.use { a ->
                val now = Native.kecs_get.invokeExact(world.handle, Native.entity(a, entity), component) as MemorySegment
                if (now == MemorySegment.NULL) { instances.remove(entity); seen.remove(entity) }
                else {
                    layout.store(script, now.reinterpret(maxOf(layout.size, 1).toLong()))
                    if (restarting.isNotEmpty()) seen[entity] = watched(now)
                }
            }
        }
    }

    // ---- one script that makes resources, registered -----------------------------------------------------------

    /**
     * A script class that makes resources, as the engine has it: an object made each time it fills what it makes, given
     * the Script node's settings, so that nothing one node's were filled with is left over for the next.
     */
    internal class RegisteredResource(private val world: World, private val type: Class<*>, val layout: ScriptLayout) {
        private val key = nextKey++
        private var said: Arena? = null     // why the last fill could not be: the engine reads it before the next

        /** The fields of what it makes, in the order they are written. */
        private val made: List<java.lang.reflect.Field> = generateSequence<Class<*>>(type) { it.superclass }.takeWhile { it != ResourceScript::class.java }
            .toList().reversed().flatMap { c -> c.declaredFields.filter { ResourceScript.Resource::class.java.isAssignableFrom(it.type) && !java.lang.reflect.Modifier.isStatic(it.modifiers) } }
            .onEach { it.isAccessible = true }

        /** What a resource is made with, as JSON: flags given as `"eSampled | eStorage"` a list of them. */
        private fun json(resource: ResourceScript.Resource): String {
            fun text(t: String) = "\"" + t.replace("\\", "\\\\").replace("\"", "\\\"") + "\""
            return resource.settings.joinToString(", ", "{", "}") { (input, value) ->
                "${text(input)}: " + when (value) {
                    is String -> if ('|' in value) value.split('|').map { it.trim() }.filter { it.isNotEmpty() }.joinToString(", ", "[", "]") { text(it) } else text(value)
                    is Boolean, is Number -> value.toString()
                    else -> text(value.toString())
                }
            }
        }

        fun register(): Boolean = Arena.ofConfined().use { a ->
            val callbacks = a.allocate(Native.RESOURCE_CALLBACKS)
            callbacks.setAtIndex(ADDRESS, 0, MemorySegment.ofAddress(key))
            callbacks.setAtIndex(ADDRESS, 1, fillStub)
            val fields = a.allocate(Native.FIELD, maxOf(layout.properties.size, 1).toLong())
            layout.properties.forEachIndexed { i, p ->
                val at = i * Native.FIELD.byteSize()
                fields.set(ADDRESS, at, a.allocateFrom(p.field.name))
                fields.set(ADDRESS, at + 8, a.allocateFrom(p.type))
                fields.set(JAVA_INT, at + 16, p.offset)
                fields.set(JAVA_INT, at + 20, p.size)
            }
            // What it makes, as an object of it makes them: each as its property's initialiser says.
            val sample = type.getDeclaredConstructor().newInstance()
            val resources = a.allocate(Native.SCRIPT_RESOURCE, maxOf(made.size, 1).toLong())
            made.forEachIndexed { i, field ->
                val resource = field.get(sample) as ResourceScript.Resource
                val at = i * Native.SCRIPT_RESOURCE.byteSize()
                resources.set(ADDRESS, at, a.allocateFrom(field.name))
                resources.set(ADDRESS, at + 8, a.allocateFrom(resource.kind))
                resources.set(ADDRESS, at + 16, a.allocateFrom(json(resource)))
            }
            resourcesLive[key] = this
            val ok = Native.kengine_resource_script_register.invokeExact(world.document, a.allocateFrom(layout.name), layout.size.toLong(),
                                                                         fields, layout.properties.size.toLong(), resources, made.size.toLong(), callbacks) as Boolean
            if (!ok) resourcesLive.remove(key)
            ok
        }

        fun unregister() {
            Arena.ofConfined().use { a ->
                Native.kengine_resource_script_unregister.invokeExact(world.document, a.allocateFrom(layout.name))
                Unit
            }
            resourcesLive.remove(key)
            said?.close()
            said = null
        }

        fun fill(contents: MemorySegment, count: Long, settings: MemorySegment, size: Long): MemorySegment {
            said?.close()
            said = null
            val all = contents.reinterpret(Native.CONTENTS.byteSize() * count)
            val node = if (count > 0) Native.text(all.get(ADDRESS, 8)) else ""
            val filled = mutableListOf<ResourceScript.Filled>()
            return try {
                val script = type.getDeclaredConstructor().newInstance() as ResourceScript
                script.world = world
                if (size >= layout.size) layout.load(script, settings.reinterpret(maxOf(layout.size, 1).toLong()))
                for (field in made) (field.get(script) as ResourceScript.Resource).name = field.name
                // Each of its images and buffers, as it was made, to be written.
                for (i in 0 until count) {
                    val c = all.asSlice(i * Native.CONTENTS.byteSize(), Native.CONTENTS.byteSize())
                    val name = Native.text(c.get(ADDRESS, 0))
                    val resource = made.firstOrNull { it.name == name }?.get(script) as? ResourceScript.Filled ?: continue
                    resource.data = c.get(ADDRESS, 56).reinterpret(c.get(JAVA_LONG, 64)).asByteBuffer().order(java.nio.ByteOrder.LITTLE_ENDIAN)
                    if (resource is ResourceScript.Image) {
                        resource.format = Native.text(c.get(ADDRESS, 24))
                        resource.width = c.get(JAVA_INT, 32)
                        resource.height = c.get(JAVA_INT, 36)
                        resource.depth = c.get(JAVA_INT, 40)
                        resource.layers = c.get(JAVA_INT, 44)
                        resource.texelBytes = c.get(JAVA_INT, 48)
                    }
                    filled += resource
                }
                script.init()
                MemorySegment.NULL
            } catch (e: Throwable) {
                val thrown = (e as? java.lang.reflect.InvocationTargetException)?.targetException ?: e
                Log.error("[scripts] ${layout.name}.init threw on $node: ${thrown.stackTraceToString()}")
                val arena = Arena.ofShared().also { said = it }
                arena.allocateFrom("it threw ${thrown.javaClass.simpleName}: ${thrown.message}")
            } finally {
                // What it was given is the engine's again: written to after this, it says so.
                filled.forEach { it.data = null }
            }
        }
    }

    // ---- one script that is a pass, registered -------------------------------------------------------------

    /**
     * A PassScript class as the engine has it: an object of it for each ScriptPass node that names it — made, given its
     * inputs and initialized as the node is built, recorded each frame, let go when the node is built again or goes.
     */
    internal class RegisteredPass(private val world: World, private val type: Class<*>, val layout: ScriptLayout) {
        private val key = nextKey++
        private class Port(val field: java.lang.reflect.Field, val output: Boolean, val writes: Boolean)

        /** Its @NodeInput and @NodeOutput members of Koral's resources, in the order they are written. */
        private val ports: List<Port> = generateSequence<Class<*>>(type) { it.superclass }.takeWhile { it != PassScript::class.java }.toList().reversed()
            .flatMap { c -> c.declaredFields.filter { !java.lang.reflect.Modifier.isStatic(it.modifiers) } }
            .mapNotNull { field ->
                val input = field.getAnnotation(NodeInput::class.java)
                val output = field.getAnnotation(NodeOutput::class.java)
                if ((input == null && output == null) || !koral.Resource::class.java.isAssignableFrom(field.type)) return@mapNotNull null
                field.isAccessible = true
                Port(field, output != null, input?.writes == true && output == null)
            }
        private val inputs = ports.filter { !it.output }
        private val outputs = ports.filter { it.output }

        /** Why one cannot be: a port of a type Koral's interface does not name, an output that is not a resource. */
        val problem: String? = ports.firstOrNull { it.field.type.simpleName !in PortTypes }?.let {
            "${it.field.name} is a ${it.field.type.simpleName}: a port is one of ${PortTypes.joinToString(", ")}"
        } ?: generateSequence<Class<*>>(type) { it.superclass }.takeWhile { it != PassScript::class.java }
            .flatMap { it.declaredFields.asSequence() }
            .firstOrNull { it.getAnnotation(NodeOutput::class.java) != null && !koral.Resource::class.java.isAssignableFrom(it.type) }
            ?.let { "${it.name} is a @NodeOutput of ${it.type.simpleName}: what a pass gives is one of Koral's resources" }

        private val objects = java.util.concurrent.ConcurrentHashMap<Long, PassScript>()
        private val said = java.util.concurrent.ConcurrentHashMap<Long, Arena>()     // why each object's last call could not be
        private val complained = java.util.concurrent.ConcurrentHashMap<Long, String>()
        private var nextObject = 1L
        private var initializeSaid: Arena? = null

        fun register(): Boolean = Arena.ofConfined().use { a ->
            val callbacks = a.allocate(Native.PASS_CALLBACKS)
            callbacks.setAtIndex(ADDRESS, 0, MemorySegment.ofAddress(key))
            callbacks.setAtIndex(ADDRESS, 1, initializeStub)
            callbacks.setAtIndex(ADDRESS, 2, prepareStub)
            callbacks.setAtIndex(ADDRESS, 3, recordStub)
            callbacks.setAtIndex(ADDRESS, 4, releaseStub)
            val fields = a.allocate(Native.FIELD, maxOf(layout.properties.size, 1).toLong())
            layout.properties.forEachIndexed { i, p ->
                val at = i * Native.FIELD.byteSize()
                fields.set(ADDRESS, at, a.allocateFrom(p.field.name))
                fields.set(ADDRESS, at + 8, a.allocateFrom(p.type))
                fields.set(JAVA_INT, at + 16, p.offset)
                fields.set(JAVA_INT, at + 20, p.size)
            }
            val declared = a.allocate(Native.PASS_PORT, maxOf(ports.size, 1).toLong())
            ports.forEachIndexed { i, port ->
                val at = i * Native.PASS_PORT.byteSize()
                declared.set(ADDRESS, at, a.allocateFrom(port.field.name))
                declared.set(ADDRESS, at + 8, a.allocateFrom(port.field.type.simpleName))
                declared.set(JAVA_BOOLEAN, at + 16, port.output)
                declared.set(JAVA_BOOLEAN, at + 17, port.writes)
            }
            passesLive[key] = this
            val ok = Native.kengine_pass_script_register.invokeExact(world.document, a.allocateFrom(layout.name), layout.size.toLong(),
                                                                     fields, layout.properties.size.toLong(), declared, ports.size.toLong(), callbacks) as Boolean
            if (!ok) passesLive.remove(key)
            ok
        }

        fun unregister() {
            Arena.ofConfined().use { a ->
                Native.kengine_pass_script_unregister.invokeExact(world.document, a.allocateFrom(layout.name))
                Unit
            }
            passesLive.remove(key)
            objects.keys.toList().forEach { release(it) }
            initializeSaid?.close()
            initializeSaid = null
        }

        private fun why(thrown: Throwable): String {
            val cause = (thrown as? java.lang.reflect.InvocationTargetException)?.targetException ?: thrown
            return "it threw ${cause.javaClass.simpleName}: ${cause.message}"
        }

        /** Says [why] once while it goes on being the same, and hands it to the engine. */
        private fun say(objectId: Long, what: String, thrown: Throwable): MemorySegment {
            val text = why(thrown)
            if (complained[objectId] != text) {
                complained[objectId] = text
                val cause = (thrown as? java.lang.reflect.InvocationTargetException)?.targetException ?: thrown
                Log.error("[scripts] ${layout.name}.$what threw: ${cause.stackTraceToString()}")
            }
            val arena = Arena.ofShared()
            said.put(objectId, arena)?.close()
            return arena.allocateFrom(text)
        }

        fun initialize(given: MemorySegment, count: Long, settings: MemorySegment, size: Long, made: MemorySegment, madeCount: Long, objectOut: MemorySegment): MemorySegment {
            initializeSaid?.close()
            initializeSaid = null
            val script = try { type.getDeclaredConstructor().newInstance() as PassScript } catch (e: Throwable) {
                return Arena.ofShared().also { initializeSaid = it }.allocateFrom("making one ${why(e)}")
            }
            script.world = world
            return try {
                // What it is wired: each a Koral object of its own, the handle its to let go of.
                val handles = given.reinterpret(ADDRESS.byteSize() * count)
                for ((i, port) in inputs.withIndex()) {
                    val handle = if (i < count) handles.getAtIndex(ADDRESS, i.toLong()) else MemorySegment.NULL
                    val resource: koral.Resource? = if (handle == MemorySegment.NULL) null else koral.resourceFromHandle(handle)
                    if (resource != null && !port.field.type.isInstance(resource)) {
                        resource.close()
                        throw IllegalArgumentException("'${port.field.name}' is a ${port.field.type.simpleName}, and is wired a ${resource.javaClass.simpleName}")
                    }
                    port.field.set(script, resource)
                }
                if (size >= layout.size) layout.load(script, settings.reinterpret(maxOf(layout.size, 1).toLong()))
                script.initialize()
                val out = made.reinterpret(ADDRESS.byteSize() * madeCount)
                for ((j, port) in outputs.withIndex()) {
                    if (j >= madeCount) break
                    val resource = port.field.get(script) as koral.Resource?
                    out.setAtIndex(ADDRESS, j.toLong(), resource?.takeIf { !it.isClosed }?.nativeHandle ?: MemorySegment.NULL)
                }
                val id = nextObject++
                objects[id] = script
                objectOut.reinterpret(8).set(JAVA_LONG, 0, id)
                MemorySegment.NULL
            } catch (e: Throwable) {
                letGo(script)
                val cause = (e as? java.lang.reflect.InvocationTargetException)?.targetException ?: e
                Log.error("[scripts] ${layout.name}.initialize threw: ${cause.stackTraceToString()}")
                Arena.ofShared().also { initializeSaid = it }.allocateFrom(why(e))
            }
        }

        fun prepare(objectId: Long, settings: MemorySegment, size: Long) {
            val script = objects[objectId] ?: return
            try {
                if (size >= layout.size) layout.load(script, settings.reinterpret(maxOf(layout.size, 1).toLong()))
                script.prepare()
            } catch (e: Throwable) {
                say(objectId, "prepare", e)
            }
        }

        fun record(objectId: Long, commands: MemorySegment): MemorySegment {
            val script = objects[objectId] ?: return MemorySegment.NULL
            return try {
                script.record(koral.commandBufferFromHandle(commands))
                complained.remove(objectId)
                MemorySegment.NULL
            } catch (e: Throwable) {
                say(objectId, "record", e)
            }
        }

        fun release(objectId: Long) {
            val script = objects.remove(objectId) ?: return
            letGo(script)
            said.remove(objectId)?.close()
            complained.remove(objectId)
        }

        /** Its destroy, then every Koral resource it holds closed: what it made, and the handles of what it was given. */
        private fun letGo(script: PassScript) {
            try { script.destroy() } catch (e: Throwable) { Log.error("[scripts] ${layout.name}.destroy threw: ${e.stackTraceToString()}") }
            for (c in generateSequence<Class<*>>(type) { it.superclass }.takeWhile { it != PassScript::class.java })
                for (field in c.declaredFields) {
                    if (java.lang.reflect.Modifier.isStatic(field.modifiers) || !koral.Resource::class.java.isAssignableFrom(field.type)) continue
                    field.isAccessible = true
                    try { (field.get(script) as koral.Resource?)?.close() } catch (_: Throwable) {}
                }
        }

        companion object {
            val PortTypes = setOf("Image", "Buffer", "ImageView", "BufferView", "Sampler", "Framebuffer", "Mesh", "Shader",
                                  "AccelerationStructure", "ComputePipeline", "GraphicsPipeline", "RayTracingPipeline")
        }
    }

    internal object PassUpcalls {
        // Each must not throw: the caller is C.
        @JvmStatic fun initialize(user: MemorySegment, inputs: MemorySegment, count: Long, settings: MemorySegment, size: Long,
                                  outputs: MemorySegment, outputCount: Long, objectOut: MemorySegment): MemorySegment =
            try { passesLive[user.address()]?.initialize(inputs, count, settings, size, outputs, outputCount, objectOut) ?: MemorySegment.NULL }
            catch (e: Throwable) { runCatching { Log.error("[scripts] a pass's initialize failed: ${e.stackTraceToString()}") }; MemorySegment.NULL }
        @JvmStatic fun prepare(user: MemorySegment, objectId: Long, settings: MemorySegment, size: Long) {
            try { passesLive[user.address()]?.prepare(objectId, settings, size) } catch (e: Throwable) { runCatching { Log.error("[scripts] a pass's prepare failed: $e") } }
        }
        @JvmStatic fun record(user: MemorySegment, objectId: Long, commands: MemorySegment): MemorySegment =
            try { passesLive[user.address()]?.record(objectId, commands) ?: MemorySegment.NULL }
            catch (e: Throwable) { runCatching { Log.error("[scripts] a pass's record failed: $e") }; MemorySegment.NULL }
        @JvmStatic fun release(user: MemorySegment, objectId: Long) {
            try { passesLive[user.address()]?.release(objectId) } catch (e: Throwable) { runCatching { Log.error("[scripts] a pass's release failed: $e") } }
        }
    }

    /** What the engine calls to fill what a script makes: one function for every such script, told apart by the number each registered with. */
    /** A Conditions class's @Condition function, as the graph runs it: its components and inputs from JSON. */
    internal class RegisteredCondition(private val world: World, val name: String, private val method: java.lang.reflect.Method, private val components: Int) {
        private val key = nextKey++
        private val parameters = method.parameters
        private var complained = false

        /** Why it cannot be one: what is wrong with how it is written. Null when nothing is. */
        val problem: String? = run {
            if (!java.lang.reflect.Modifier.isStatic(method.modifiers)) return@run "a condition is static: in the class's companion object, @JvmStatic, or in an object"
            if (method.returnType != java.lang.Boolean.TYPE) return@run "a condition returns a Boolean: whether to keep the entity"
            if (components < 0 || components > parameters.size) return@run "@Condition($components) says $components components, and it takes ${parameters.size} arguments"
            parameters.forEachIndexed { i, parameter ->
                val type = parameter.type
                if (i < components && !ConditionValues.isComponent(type))
                    return@run "'${parameter.name}' is one of its $components components, and a ${type.simpleName} is none: an EntityMesh, or a Data class or a script of a script's"
                if (i < components && parameters.take(i).any { it.type == type }) return@run "'${parameter.name}' is a ${type.simpleName} again: an entity has one of each"
                if (i >= components && ConditionValues.portType(type) == null)
                    return@run "its input '${parameter.name}' is a ${type.simpleName}: an input is a number, a Boolean, a String, a vector, a MeshLayout, a list of strings, or a component of a script's"
            }
            null
        }

        fun register(): Boolean = Arena.ofConfined().use { a ->
            val callbacks = a.allocate(Native.CONDITION_CALLBACKS)
            callbacks.setAtIndex(ADDRESS, 0, MemorySegment.ofAddress(key))
            callbacks.setAtIndex(ADDRESS, 1, testStub)
            val names = a.allocate(ADDRESS, maxOf(components, 1).toLong())
            for (i in 0 until components) names.setAtIndex(ADDRESS, i.toLong(), a.allocateFrom(ConditionValues.componentName(parameters[i].type)))
            val count = parameters.size - components
            val inputs = a.allocate(Native.CONDITION_INPUT, maxOf(count, 1).toLong())
            for (i in 0 until count) {
                val parameter = parameters[components + i]
                val at = i * Native.CONDITION_INPUT.byteSize()
                inputs.set(ADDRESS, at, a.allocateFrom(parameter.name))
                inputs.set(ADDRESS, at + 8, a.allocateFrom(ConditionValues.portType(parameter.type)!!))
                inputs.set(ADDRESS, at + 16, MemorySegment.NULL)
            }
            method.isAccessible = true
            conditionsLive[key] = this
            val ok = Native.kengine_condition_register.invokeExact(world.document, a.allocateFrom(name), names, components.toLong(), inputs, count.toLong(), callbacks) as Boolean
            if (!ok) conditionsLive.remove(key)
            ok
        }

        fun unregister() {
            Arena.ofConfined().use { a ->
                Native.kengine_condition_unregister.invokeExact(world.document, a.allocateFrom(name))
                Unit
            }
            conditionsLive.remove(key)
        }

        fun test(given: String, values: String): Boolean {
            val c = ConditionValues.parse(given) as? List<*> ?: emptyList<Any?>()
            val v = ConditionValues.parse(values) as? List<*> ?: emptyList<Any?>()
            val arguments = Array(parameters.size) { i ->
                val json = if (i < components) c.getOrNull(i) else v.getOrNull(i - components)
                ConditionValues.from(json, parameters[i].type)
            }
            return try {
                method.invoke(null, *arguments) == true
            } catch (e: java.lang.reflect.InvocationTargetException) {
                // Said once, not once an entity: and the entity is not kept.
                if (!complained) Log.error("[scripts] $name threw ${e.targetException.javaClass.simpleName}: ${e.targetException.message}")
                complained = true
                false
            }
        }
    }

    /** A GraphFunctions class's @GraphFunction function, as a ScriptFunction node calls it. */
    internal class RegisteredFunction(private val world: World, val name: String, private val method: java.lang.reflect.Method) {
        private val key = nextKey++
        private val parameters = method.parameters
        private val takes = parameters.map { it.type to (FunctionValues.of(it.type)?.second ?: 0) }
        private val returns = FunctionValues.of(method.returnType)?.second ?: 0      // how many numbers: each, of an array
        private var given: Arena? = null    // an array it returned: the engine reads it before the next call
        private var list: MemorySegment = MemorySegment.NULL
        private var complained = false
        private var said: Arena? = null     // why the last call could not be: the engine reads it before the next

        /** Why it cannot be one: what is wrong with how it is written. Null when nothing is. */
        val problem: String? = run {
            val can = "a number (Float, Double, Int), a Boolean, a Vec2, Vec3 or Vec4, or a Mat4, or an array of them"
            if (!java.lang.reflect.Modifier.isStatic(method.modifiers)) return@run "a graph's function is static: in the class's companion object, @JvmStatic, or in an object, @JvmStatic"
            if (FunctionValues.of(method.returnType) == null) return@run "it returns a ${method.returnType.simpleName}: what it returns is $can"
            for (parameter in parameters)
                if (FunctionValues.of(parameter.type) == null) return@run "its argument '${parameter.name}' is a ${parameter.type.simpleName}: an argument is $can"
            null
        }

        fun register(): Boolean = Arena.ofConfined().use { a ->
            val callbacks = a.allocate(Native.FUNCTION_CALLBACKS)
            callbacks.setAtIndex(ADDRESS, 0, MemorySegment.ofAddress(key))
            callbacks.setAtIndex(ADDRESS, 1, callStub)
            val arguments = a.allocate(Native.FUNCTION_ARGUMENT, maxOf(parameters.size, 1).toLong())
            parameters.forEachIndexed { i, parameter ->
                val at = i * Native.FUNCTION_ARGUMENT.byteSize()
                arguments.set(ADDRESS, at, a.allocateFrom(parameter.name))
                arguments.set(ADDRESS, at + 8, a.allocateFrom(FunctionValues.of(parameter.type)!!.first))
                arguments.set(ADDRESS, at + 16, MemorySegment.NULL)
            }
            method.isAccessible = true
            functionsLive[key] = this
            val ok = Native.kengine_function_register.invokeExact(world.document, a.allocateFrom(name), arguments, parameters.size.toLong(),
                                                                  a.allocateFrom(FunctionValues.of(method.returnType)!!.first), callbacks) as Boolean
            if (!ok) functionsLive.remove(key)
            ok
        }

        fun unregister() {
            Arena.ofConfined().use { a ->
                Native.kengine_function_unregister.invokeExact(world.document, a.allocateFrom(name))
                Unit
            }
            functionsLive.remove(key)
            said?.close()
            said = null
            given?.close()
            given = null
            list = MemorySegment.NULL
        }

        fun call(numbers: MemorySegment, counts: MemorySegment, result: MemorySegment, listed: MemorySegment, listCount: MemorySegment): MemorySegment {
            said?.close()
            said = null
            return try {
                val lengths = counts.reinterpret(takes.size * 8L)
                val length = IntArray(takes.size) { lengths.getAtIndex(JAVA_LONG, it.toLong()).toInt() }
                val all = numbers.reinterpret(length.sum() * 8L)
                var at = 0
                val arguments = Array(takes.size) { i -> FunctionValues.from(all, at, takes[i].first, length[i]).also { at += length[i] } }
                val returned = method.invoke(null, *arguments)
                if (!method.returnType.isArray) {
                    FunctionValues.into(returned, result.reinterpret(returns * 8L))
                } else {
                    // None is a list of nothing.
                    val things = if (returned == null) 0 else java.lang.reflect.Array.getLength(returned)
                    if (list.byteSize() < maxOf(things, 1) * returns * 8L) {
                        given?.close()
                        given = Arena.ofShared().also { list = it.allocate(maxOf(things, 1) * returns * 8L, 8) }
                    }
                    for (i in 0 until things) FunctionValues.into(java.lang.reflect.Array.get(returned!!, i), list, i * returns)
                    listed.reinterpret(8).set(ADDRESS, 0, list)
                    listCount.reinterpret(8).set(JAVA_LONG, 0, things.toLong() * returns)
                }
                MemorySegment.NULL
            } catch (e: Throwable) {
                val cause = (e as? java.lang.reflect.InvocationTargetException)?.targetException ?: e
                // Said once, whatever the number of elements: the node says it too, of the first.
                if (!complained) { complained = true; Log.error("[scripts] $name threw: ${cause.stackTraceToString()}") }
                Arena.ofShared().also { said = it }.allocateFrom("it threw ${cause.javaClass.simpleName}: ${cause.message}")
            }
        }
    }

    internal object FunctionUpcalls {
        // It must not throw: the caller is C.
        @JvmStatic fun call(user: MemorySegment, given: MemorySegment, lengths: MemorySegment, count: Long, result: MemorySegment, list: MemorySegment, listCount: MemorySegment): MemorySegment =
            try { functionsLive[user.address()]?.call(given, lengths, result, list, listCount) ?: MemorySegment.NULL }
            catch (e: Throwable) { runCatching { Log.error("[scripts] a graph's function failed: $e") }; MemorySegment.NULL }
    }

    internal object ConditionUpcalls {
        @JvmStatic fun test(user: MemorySegment, components: MemorySegment, inputs: MemorySegment): Int =
            // Must not throw: the caller is C.
            try {
                if (conditionsLive[user.address()]?.test(Native.text(components), Native.text(inputs)) == true) 1 else 0
            } catch (e: Throwable) {
                runCatching { Log.error("[scripts] a condition failed: ${e.stackTraceToString()}") }
                0
            }
    }

    internal object ResourceUpcalls {
        @JvmStatic fun fill(user: MemorySegment, contents: MemorySegment, count: Long, settings: MemorySegment, size: Long): MemorySegment =
            // Must not throw: the caller is C.
            try {
                resourcesLive[user.address()]?.fill(contents, count, settings, size) ?: MemorySegment.NULL
            } catch (e: Throwable) {
                runCatching { Log.error("[scripts] a fill failed: ${e.stackTraceToString()}") }
                MemorySegment.NULL
            }
    }

    /** What the engine calls: nine functions for every script type, told apart by the number each registered with. */
    internal object Upcalls {
        private fun dispatch(hook: Hook, user: MemorySegment, entity: MemorySegment, data: MemorySegment, time: Float) {
            // Must not throw: the caller is C.
            try {
                live[user.address()]?.call(hook, Native.entity(entity), data, time)
            } catch (e: Throwable) {
                runCatching { Log.error("[scripts] $hook failed: ${e.stackTraceToString()}") }
            }
        }
        @JvmStatic fun created(user: MemorySegment, entity: MemorySegment, data: MemorySegment) = dispatch(Hook.Created, user, entity, data, 0f)
        @JvmStatic fun enabled(user: MemorySegment, entity: MemorySegment, data: MemorySegment) = dispatch(Hook.Enabled, user, entity, data, 0f)
        @JvmStatic fun started(user: MemorySegment, entity: MemorySegment, data: MemorySegment) = dispatch(Hook.Started, user, entity, data, 0f)
        @JvmStatic fun fixedUpdate(user: MemorySegment, entity: MemorySegment, data: MemorySegment, step: Float) = dispatch(Hook.FixedUpdate, user, entity, data, step)
        @JvmStatic fun update(user: MemorySegment, entity: MemorySegment, data: MemorySegment, delta: Float) = dispatch(Hook.Update, user, entity, data, delta)
        @JvmStatic fun lateUpdate(user: MemorySegment, entity: MemorySegment, data: MemorySegment, delta: Float) = dispatch(Hook.LateUpdate, user, entity, data, delta)
        @JvmStatic fun prepare(user: MemorySegment, entity: MemorySegment, data: MemorySegment) = dispatch(Hook.Prepare, user, entity, data, 0f)
        @JvmStatic fun disabled(user: MemorySegment, entity: MemorySegment, data: MemorySegment) = dispatch(Hook.Disabled, user, entity, data, 0f)
        @JvmStatic fun destroyed(user: MemorySegment, entity: MemorySegment, data: MemorySegment) = dispatch(Hook.Destroyed, user, entity, data, 0f)
    }

    private companion object {
        var nextKey = 1L

        /**
         * Whether [type] does something of its own for [hook]. A script as written before its pieces: a function of that
         * hook that is not Script's or GraphicsScript's. One now: the piece it takes, and a function of its own where the
         * piece has one that does nothing.
         */
        fun overrides(type: Class<*>, hook: Hook): Boolean {
            val legacy = Script::class.java.isAssignableFrom(type)
            val bases = setOf<Class<*>>(Setup::class.java, Script::class.java, GraphicsScript::class.java)
            fun own(name: String, timed: Boolean): Boolean {
                val method = runCatching { if (timed) type.getMethod(name, Float::class.javaPrimitiveType) else type.getMethod(name) }.getOrNull() ?: return false
                return method.declaringClass !in bases && !method.declaringClass.isInterface
            }
            fun takes(piece: Class<*>) = piece.isAssignableFrom(type)
            return when (hook) {
                Hook.Created -> legacy && own("onCreated", false)
                Hook.Enabled -> own("onEnabled", false)
                Hook.Started -> own(if (legacy) "start" else "initialize", false)
                Hook.FixedUpdate -> if (legacy) own("fixedUpdate", true) else takes(FixedStep::class.java)
                Hook.Update -> if (legacy) own("update", true) else takes(PerFrame::class.java)
                Hook.LateUpdate -> if (legacy) own("lateUpdate", true) else takes(PerFrame::class.java) && own("lateUpdate", true)
                // A generator is looked at before each frame is drawn too: made again when its fields have changed.
                Hook.Prepare -> if (legacy) GraphicsScript::class.java.isAssignableFrom(type) && own("prepare", false) else takes(BeforeDraw::class.java) || takes(MeshGenerator::class.java) || takes(ImageGenerator::class.java)
                Hook.Disabled -> own("onDisabled", false)
                Hook.Destroyed -> own("onDestroyed", false)
            }
        }
        val live = HashMap<Long, Registered>()
        val resourcesLive = HashMap<Long, RegisteredResource>()
        val passesLive = HashMap<Long, RegisteredPass>()
        private fun passStub(name: String, descriptor: java.lang.foreign.FunctionDescriptor): MemorySegment =
            Koral.linker.upcallStub(MethodHandles.lookup().findStatic(PassUpcalls::class.java, name, descriptor.toMethodType()), descriptor, Arena.global())
        val initializeStub: MemorySegment by lazy { passStub("initialize", Native.PASS_INITIALIZE) }
        val prepareStub: MemorySegment by lazy { passStub("prepare", Native.PASS_PREPARE) }
        val recordStub: MemorySegment by lazy { passStub("record", Native.PASS_RECORD) }
        val releaseStub: MemorySegment by lazy { passStub("release", Native.PASS_RELEASE) }
        val conditionsLive = HashMap<Long, RegisteredCondition>()
        val functionsLive = HashMap<Long, RegisteredFunction>()
        val callStub: MemorySegment by lazy {
            Koral.linker.upcallStub(MethodHandles.lookup().findStatic(FunctionUpcalls::class.java, "call", Native.FUNCTION_CALL.toMethodType()), Native.FUNCTION_CALL, Arena.global())
        }
        val testStub: MemorySegment by lazy {
            Koral.linker.upcallStub(MethodHandles.lookup().findStatic(ConditionUpcalls::class.java, "test", Native.TEST.toMethodType()), Native.TEST, Arena.global())
        }
        val fillStub: MemorySegment by lazy {
            Koral.linker.upcallStub(MethodHandles.lookup().findStatic(ResourceUpcalls::class.java, "fill", Native.FILL.toMethodType()), Native.FILL, Arena.global())
        }

        /** One stub a hook, in the order the C struct has them, for as long as the program runs. */
        val stubs: List<MemorySegment> by lazy {
            val lookup = MethodHandles.lookup()
            listOf("created" to false, "enabled" to false, "started" to false, "fixedUpdate" to true, "update" to true, "lateUpdate" to true,
                   "prepare" to false, "disabled" to false, "destroyed" to false).map { (name, timed) ->
                val descriptor = if (timed) Native.TIMED else Native.PLAIN
                Koral.linker.upcallStub(lookup.findStatic(Upcalls::class.java, name, descriptor.toMethodType()), descriptor, Arena.global())
            }
        }
    }
}

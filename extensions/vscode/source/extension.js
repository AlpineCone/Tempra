// The compiler does the work: `tempra language-server` knows the code, and `tempra debug-adapter`
// starts the debugger of the system. This connects both with Visual Studio Code.

const childProcess = require("node:child_process");
const fs = require("node:fs");
const path = require("node:path");
const vscode = require("vscode");
const { LanguageClient } = require("vscode-languageclient/node");

const Releases = "https://github.com/AlpineCone/Tempra/releases/latest";

let client = null;

function compiler()
{
    return vscode.workspace.getConfiguration("tempra").get("compiler") || "tempra";
}

/// Runs the compiler, and returns what it prints. Throws an error with its messages.
function ask(folder, ...given)
{
    return askAndWatch(folder, () => {}, ...given);
}

/// The lines that name the files while they are compiled. Older versions of the compiler begin them with a word.
const compiled = /^(?:compiling )?(\[\d+\/\d+\] .*)\r?\n/gm;

/// The same, and `show` gets the name of each file when it is compiled.
function askAndWatch(folder, show, ...given)
{
    return new Promise((resolve, reject) =>
    {
        const child = childProcess.execFile(compiler(), given, { cwd: folder, maxBuffer: 1 << 26 }, (error, output, problems) =>
        {
            if (error)
            {
                reject(new Error(problems.replace(compiled, "").trim() || error.message, { cause: error }));
            }
            else
            {
                resolve(output);
            }
        });
        child.stderr?.on("data", (text) =>
        {
            const last = [...text.matchAll(compiled)].at(-1);
            if (last)
            {
                show(last[1]);
            }
        });
    });
}

async function explainMissingCompiler()
{
    const choice = await vscode.window.showErrorMessage(`The Tempra compiler '${compiler()}' cannot be started.`, "Get Tempra", "Choose Its Path");
    if (choice === "Get Tempra")
    {
        await vscode.env.openExternal(vscode.Uri.parse(Releases));
    }
    else if (choice === "Choose Its Path")
    {
        await vscode.commands.executeCommand("workbench.action.openSettings", "tempra.compiler");
    }
}

async function startServer()
{
    try
    {
        await ask(undefined, "version");
    }
    catch
    {
        explainMissingCompiler();
        return;
    }
    const program = { command: compiler(), args: ["language-server"] };
    client = new LanguageClient("tempra", "Tempra", program, { documentSelector: [{ language: "tempra" }] });
    await client.start();
}

async function stopServer()
{
    const old = client;
    client = null;
    await old?.stop();
}

/// The folder of the project that a file belongs to, or null.
function projectOf(file)
{
    for (let folder = path.dirname(file); ; folder = path.dirname(folder))
    {
        if (fs.existsSync(path.join(folder, "project.tempra")))
        {
            return folder;
        }
        if (folder === path.dirname(folder))
        {
            return null;
        }
    }
}

/// What the commands work on: a folder, and a file if that has no project.
function subject()
{
    const file = vscode.window.activeTextEditor?.document;
    if (file?.languageId === "tempra" && file.uri.scheme === "file")
    {
        const project = projectOf(file.fileName);
        return project ? { folder: project, files: [] } : { folder: path.dirname(file.fileName), files: [path.basename(file.fileName)] };
    }
    const folder = vscode.workspace.workspaceFolders?.[0]?.uri.fsPath;
    return folder && fs.existsSync(path.join(folder, "project.tempra")) ? { folder, files: [] } : null;
}

/// Lets the user choose if the project has more than one program. Null if nothing is chosen.
async function chooseOutput(what)
{
    if (what.files.length > 0)
    {
        return what.files;
    }
    const lines = (await ask(what.folder, "outputs")).trim().split(/\r?\n/).map((line) => line.split("\t"));
    const programs = lines.filter(([, kind]) => kind === "program").map(([name]) => name);
    if (programs.length < 2)
    {
        return programs;
    }
    const chosen = await vscode.window.showQuickPick(programs, { placeHolder: "Which program?" });
    return chosen ? [chosen] : null;
}

function makeTask(folder, definition)
{
    const given = [definition.command, ...(definition.arguments ?? [])];
    const execution = new vscode.ProcessExecution(compiler(), given, { cwd: folder });
    const task = new vscode.Task(definition, vscode.TaskScope.Workspace, given.join(" "), "tempra", execution, "$tempra");
    task.group = { build: vscode.TaskGroup.Build, test: vscode.TaskGroup.Test }[definition.command];
    task.presentationOptions = { clear: true, focus: definition.command === "run" };
    return task;
}

async function runCommand(command)
{
    const what = subject();
    if (!what)
    {
        vscode.window.showInformationMessage("Open a Tempra file first.");
        return;
    }
    await vscode.workspace.saveAll(false);
    const given = command === "run" ? await chooseOutput(what) : what.files;
    if (given)
    {
        await vscode.tasks.executeTask(makeTask(what.folder, { type: "tempra", command, arguments: given }));
    }
}

const tasks = {
    provideTasks()
    {
        const what = subject();
        return what ? ["build", "run", "test"].map((command) => makeTask(what.folder, { type: "tempra", command, arguments: what.files })) : [];
    },
    resolveTask(task)
    {
        const folder = subject()?.folder ?? vscode.workspace.workspaceFolders?.[0]?.uri.fsPath;
        return makeTask(folder, task.definition);
    },
};

/// Builds the program before it is debugged, and says where it is.
async function buildForDebugger(wanted)
{
    const what = wanted.file ? { folder: path.dirname(wanted.file), files: [path.basename(wanted.file)] } : subject();
    if (!what)
    {
        throw new Error("Open a Tempra file first.");
    }
    const given = wanted.output ? [wanted.output] : await chooseOutput(what);
    if (!given)
    {
        return null;
    }
    await vscode.workspace.saveAll(false);
    const show = { location: vscode.ProgressLocation.Notification, title: "Building" };
    const written = await vscode.window.withProgress(show, (progress) =>
        askAndWatch(what.folder, (message) => progress.report({ message }), "build", "-O0", ...given));
    const built = [...written.matchAll(/^built (.*)$/gm)].map((line) => line[1].trim());
    if (what.files.length > 0)
    {
        const made = path.join(what.folder, path.parse(what.files[0]).name);
        return { program: fs.existsSync(made + ".exe") ? made + ".exe" : made, folder: what.folder };
    }
    return { program: path.resolve(what.folder, built.at(-1)), folder: what.folder };
}

const debugging = {
    async resolveDebugConfigurationWithSubstitutedVariables(_, wanted)
    {
        const result = { type: "tempra", request: "launch", name: "Debug", ...wanted };
        try
        {
            if (!result.program)
            {
                const made = await buildForDebugger(result);
                if (!made)
                {
                    return undefined;
                }
                result.program = made.program;
                result.cwd ??= made.folder;
            }
            const [kind, script] = (await ask(undefined, "debug-adapter", "--describe")).trim().split(/\r?\n/);
            if (kind === "lldb")
            {
                result.initCommands = [`command script import "${script}"`, ...(result.initCommands ?? [])];
            }
        }
        catch (error)
        {
            vscode.window.showErrorMessage(error.message);
            return undefined;
        }
        return result;
    },
    createDebugAdapterDescriptor()
    {
        return new vscode.DebugAdapterExecutable(compiler(), ["debug-adapter"]);
    },
};

exports.activate = async (context) =>
{
    const command = (name, work) => vscode.commands.registerCommand(`tempra.${name}`, work);
    context.subscriptions.push(
        command("run", () => runCommand("run")),
        command("build", () => runCommand("build")),
        command("test", () => runCommand("test")),
        command("debug", () => vscode.debug.startDebugging(undefined, { type: "tempra", request: "launch", name: "Debug" })),
        command("restart", async () =>
        {
            await stopServer();
            await startServer();
        }),
        vscode.tasks.registerTaskProvider("tempra", tasks),
        vscode.debug.registerDebugConfigurationProvider("tempra", debugging),
        vscode.debug.registerDebugAdapterDescriptorFactory("tempra", debugging),
        vscode.workspace.onDidChangeConfiguration(async (change) =>
        {
            if (change.affectsConfiguration("tempra.compiler"))
            {
                await stopServer();
                await startServer();
            }
        }));
    await startServer();
};

exports.deactivate = stopServer;

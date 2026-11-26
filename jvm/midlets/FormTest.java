import javax.microedition.lcdui.Choice;
import javax.microedition.lcdui.ChoiceGroup;
import javax.microedition.lcdui.Command;
import javax.microedition.lcdui.CommandListener;
import javax.microedition.lcdui.DateField;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Displayable;
import javax.microedition.lcdui.Form;
import javax.microedition.lcdui.Gauge;
import javax.microedition.lcdui.Item;
import javax.microedition.lcdui.ItemCommandListener;
import javax.microedition.lcdui.ItemStateListener;
import javax.microedition.lcdui.StringItem;
import javax.microedition.lcdui.TextField;
import javax.microedition.lcdui.Ticker;
import javax.microedition.midlet.MIDlet;

/* A Form with every item kind; changes and commands are printed for tests.test_jvm. */
public class FormTest extends MIDlet implements ItemStateListener, ItemCommandListener, CommandListener {
    private final Command exit = new Command("Выход", Command.EXIT, 1);
    private final Command press = new Command("Нажать", Command.ITEM, 1);

    protected void startApp() {
        Form form = new Form("Форма");
        form.append("Простой текст на форме, достаточно длинный, чтобы перенестись.");
        form.append(new TextField("Имя", "", 20, TextField.ANY));
        form.append(new ChoiceGroup("Цвет", Choice.EXCLUSIVE, new String[] {"Красный", "Зелёный", "Синий"}, null));
        form.append(new ChoiceGroup("Размер", Choice.POPUP, new String[] {"S", "M", "L"}, null));
        form.append(new Gauge("Громкость", true, 10, 5));
        DateField date = new DateField("Дата", DateField.DATE);
        date.setDate(new java.util.Date(0));
        form.append(date);
        StringItem button = new StringItem(null, "Кнопка", Item.BUTTON);
        button.setDefaultCommand(press);
        button.setItemCommandListener(this);
        form.append(button);
        form.setTicker(new Ticker("Бегущая строка"));
        form.addCommand(exit);
        form.setCommandListener(this);
        form.setItemStateListener(this);
        Display.getDisplay(this).setCurrent(form);
        System.out.println("startApp " + form.size());
    }

    public void itemStateChanged(Item item) {
        String value = "";
        if (item instanceof TextField) value = ((TextField) item).getString();
        else if (item instanceof ChoiceGroup) value = String.valueOf(((ChoiceGroup) item).getSelectedIndex());
        else if (item instanceof Gauge) value = String.valueOf(((Gauge) item).getValue());
        System.out.println("state " + item.getLabel() + " " + value);
    }

    public void commandAction(Command c, Item item) {
        System.out.println("item " + c.getLabel());
    }

    public void commandAction(Command c, Displayable d) {
        if (c == exit) notifyDestroyed();
    }

    protected void pauseApp() {}
    protected void destroyApp(boolean unconditional) {}
}
